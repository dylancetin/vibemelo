// Resynthesis: renders a track's timeline with all note edits applied.
//
// Everything is computed on the "local grid": sample j is track-local time j / sourceRate, which for audio
// playing in place is source sample j. The timeline is cut into regions (notes and the gaps between them)
// that are joined with short crossfades:
//   - gaps play the source in place, or nothing where that source audio belongs to a note that was moved
//     or stretched;
//   - notes whose audio is unchanged (only level edits) are the source times a gain envelope;
//   - all other notes are resynthesised. Notes that follow each other without a break in the source are
//     resynthesised as one "chain", so pitch and time edits flow through the note boundary.
//
// A chain is rendered by pitch-synchronous overlap-add. Synthesis marks are laid along the output; each
// takes a two-period grain around the analysis mark nearest to its source time (see SourceAnalysis.cpp).
// Mark spacing sets the pitch, the walk through the source sets the timing, and reading the grain faster
// or slower moves the formants. Where nothing is changed, synthesis marks coincide with analysis marks and
// the overlap-add reproduces the source, which is why a chain can meet untouched audio without a seam.
//
// Chunk independence: every output sample is a pure function of the request's notes and its absolute
// sample index. Marks are always derived from the start of the chain, never from the start of the range.
#include "Renderer.h"
#include "SourceAnalysis.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace vm
{
namespace
{
    using i64 = std::int64_t;
    constexpr double kPi = 3.14159265358979323846;

    constexpr double kCrossfade = 0.004; // half length of the crossfade between regions, seconds
    constexpr double kBlend = 0.015;     // half length of the pitch / formant blend between chained notes
    constexpr double kEdgeRamp = 0.030;  // pitch / formant ramp where a chain meets untouched audio
    constexpr double kLock = 0.060;      // length of the phase lock at the end of such a chain
    constexpr double kMargin = 0.060;    // chains are synthesised this far beyond their ends
    constexpr double kFar = 1.0e17;

    inline i64 floorDiv (i64 a, i64 b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

    inline double smooth01 (double x)
    {
        x = std::clamp (x, 0.0, 1.0);
        return x * x * (3.0 - 2.0 * x);
    }

    double besselI0 (double x)
    {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 40; ++k)
        {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;
        }
        return sum;
    }
    double kaiser (double t, double beta) // t in -1..1
    {
        return std::abs (t) >= 1.0 ? 0.0 : besselI0 (beta * std::sqrt (1.0 - t * t)) / besselI0 (beta);
    }
    double sinc (double x) { return std::abs (x) < 1.0e-9 ? 1.0 : std::sin (kPi * x) / (kPi * x); }

    /** 16-tap fractional delay filters for reading the source between samples. Phase 0 is the identity. */
    struct Kernel
    {
        static constexpr int taps = 16, before = 7, phases = 512;
        std::vector<float> rows;

        Kernel() : rows ((std::size_t) ((phases + 1) * taps))
        {
            for (int p = 0; p <= phases; ++p)
            {
                const double frac = double (p) / double (phases);
                double c[taps], sum = 0.0;
                for (int j = 0; j < taps; ++j)
                {
                    const double x = double (j - before) - frac;
                    c[j] = sinc (x) * kaiser (x / 8.0, 6.5);
                    sum += c[j];
                }
                for (int j = 0; j < taps; ++j) rows[(std::size_t) (p * taps + j)] = float (c[j] / sum);
            }
        }
        static const Kernel& get()
        {
            static const Kernel k;
            return k;
        }
        /** Coefficients for a fractional position frac in [0, 1): out = sum coef[j] * x[i0 - before + j]. */
        void coefficients (double frac, float* coef) const
        {
            const double ph = frac * double (phases);
            const int r = std::clamp ((int) ph, 0, phases - 1);
            const float f = float (ph - double (r));
            const float* a = rows.data() + r * taps;
            const float* b = a + taps;
            for (int j = 0; j < taps; ++j) coef[j] = a[j] + f * (b[j] - a[j]);
        }
    };

    /** Windowed sinc prototype for the output sample-rate conversion. */
    struct Prototype
    {
        static constexpr int zeros = 12, res = 256;
        std::vector<float> v;
        Prototype() : v ((std::size_t) (zeros * res + 2), 0.0f)
        {
            for (int i = 0; i <= zeros * res; ++i)
            {
                const double y = double (i) / double (res);
                v[(std::size_t) i] = float (sinc (y) * kaiser (y / double (zeros), 9.0));
            }
        }
        static const Prototype& get()
        {
            static const Prototype p;
            return p;
        }
        float at (double y) const
        {
            y = std::abs (y) * double (res);
            if (y >= double (zeros * res)) return 0.0f;
            const auto i = (std::size_t) y;
            const float f = float (y - double (i));
            return v[i] + f * (v[i + 1] - v[i]);
        }
    };

    // ---- plan: regions, chains ---------------------------------------------------------------------

    struct Geom
    {
        const Note* n = nullptr;
        double d0 = 0.0, d1 = 0.0; // local samples on the timeline
        double s0 = 0.0, s1 = 0.0; // source samples
        bool identity = false;     // plays its source slice in place, unstretched
        bool processed = false;    // needs resynthesis
        float gain = 1.0f;         // gainDb and mute
        bool shaped = false;       // has fades or attack shaping
    };

    enum class RegionType { Pass, Silent, NotePass, NoteProc };

    struct Region
    {
        double b0 = 0.0, b1 = 0.0;
        RegionType type = RegionType::Pass;
        int note = -1;  // index into Plan::geoms
        int chain = -1; // index into Plan::chains
        // crossfades with the neighbours: fades in over [inA, inB] and out over [outA, outB]
        double inA = 0.0, inB = 0.0, outA = 0.0, outB = 0.0;
    };

    /** One linear piece of a note's time map, with its stretch concentrated away from transients:
        u(s) = d0 + a (s - s0) + b (W(s) - W(s0)), W = integral of the source's stretch weight. */
    struct Seg
    {
        double s0 = 0.0, s1 = 0.0, d0 = 0.0, d1 = 0.0, a = 1.0, b = 0.0, w0 = 0.0;
    };

    struct ChainNote
    {
        int geom = -1;
        std::vector<Seg> segs;
        NotePitchCurve curve;
        bool pitchEdit = false;
        double logAlpha = 0.0; // formant shift, octaves
    };

    struct Chain
    {
        int rFirst = 0, rLast = 0;
        bool entryCont = false, exitCont = false; // meets audio playing in place, continuous in the source
        bool entryRamp = false, exitRamp = false; // ... and voiced there: pitch and formants must not step
        bool built = false;
        std::vector<ChainNote> notes;
        std::vector<double> um; // synthesis marks, local samples
        double d0 = 0.0, d1 = 0.0, s0 = 0.0, s1 = 0.0;
    };

    struct AttackTable
    {
        bool built = false;
        std::vector<float> gain; // per envelope cell from the note's source start
    };

    struct Grain
    {
        double u = 0.0, c = 0.0;   // output centre, source centre
        double L = 1.0, R = 1.0;   // half lengths in output samples
        double alpha = 1.0;        // source samples read per output sample
        float gain = 1.0f;
        bool noise = false;        // not tied to an analysis mark
        bool cohL = true, cohR = true; // amplitude-complementary (true) or power-complementary window half
    };

    struct Plan
    {
        const PreparedSource& p;
        double fs = 44100.0;
        std::vector<Geom> geoms;
        std::vector<Region> regs;
        std::vector<Chain> chains;
        std::vector<AttackTable> attack; // per geom

        explicit Plan (const PreparedSource& src) : p (src), fs (src.sampleRate) {}
    };

    void buildPlan (Plan& plan, const std::vector<Note>* notes, const std::vector<SourceRange>* removed,
                    const std::vector<SourceRange>* material, double offset)
    {
        const double fs = plan.fs;
        if (notes != nullptr)
        {
            plan.geoms.reserve (notes->size());
            for (const auto& n : *notes)
            {
                Geom g;
                g.n = &n;
                g.s0 = n.srcStart * fs;
                g.s1 = n.srcEnd * fs;
                g.d0 = (n.start - offset) * fs;
                g.d1 = (n.end - offset) * fs;
                if (! (std::isfinite (g.s0) && std::isfinite (g.s1) && std::isfinite (g.d0) && std::isfinite (g.d1))) continue;
                if (g.s1 < g.s0 + 1.0 || g.d1 < g.d0 + 1.0) continue;

                bool id = std::abs (g.d0 - g.s0) < 1.0e-3 && std::abs (g.d1 - g.s1) < 1.0e-3;
                for (const auto& h : n.timeHandles)
                    if (std::abs ((h.dstTime - offset) * fs - h.srcTime * fs) > 1.0e-3) id = false;
                if (id)
                {
                    g.d0 = g.s0;
                    g.d1 = g.s1;
                }
                g.identity = id;
                const bool pitchEdits = n.kind == NoteKind::Pitched
                    && (n.pitchShift != 0.0f || n.pitchModulation != 1.0f || n.pitchDrift != 1.0f || n.formantShift != 0.0f);
                g.processed = ! n.muted && (! id || pitchEdits);
                g.gain = n.muted ? 0.0f : float (dbToGain (n.gainDb));
                g.shaped = n.fadeIn > 0.0f || n.fadeOut > 0.0f || n.attackSpeed != 0.0f;
                plan.geoms.push_back (g);
            }
            if (! std::is_sorted (plan.geoms.begin(), plan.geoms.end(), [] (const Geom& a, const Geom& b) { return a.d0 < b.d0; }))
                std::stable_sort (plan.geoms.begin(), plan.geoms.end(), [] (const Geom& a, const Geom& b) { return a.d0 < b.d0; });
        }
        plan.attack.resize (plan.geoms.size());

        // source ranges whose audio has been taken elsewhere: they are silent where no note covers them
        std::vector<std::pair<double, double>> displaced;
        for (const auto& g : plan.geoms)
            if (! g.identity) displaced.emplace_back (g.s0, g.s1);
        if (removed != nullptr)
            for (const auto& r : *removed)
                if (std::isfinite (r.start) && std::isfinite (r.end) && r.end > r.start) displaced.emplace_back (r.start * fs, r.end * fs);
        std::sort (displaced.begin(), displaced.end());
        {
            std::size_t w = 0;
            for (std::size_t i = 0; i < displaced.size(); ++i)
            {
                if (w > 0 && displaced[i].first <= displaced[w - 1].second)
                    displaced[w - 1].second = std::max (displaced[w - 1].second, displaced[i].second);
                else
                    displaced[w++] = displaced[i];
            }
            displaced.resize (w);
        }

        auto& regs = plan.regs;
        const auto addGap = [&] (double g0, double g1)
        {
            const std::size_t firstOfGap = regs.size();
            const auto push = [&] (double a, double b, RegionType type)
            {
                if (b - a < 1.0 && regs.size() > firstOfGap) { regs.back().b1 = b; return; } // absorb slivers
                if (regs.size() > firstOfGap && regs.back().type == type) { regs.back().b1 = b; return; }
                Region r;
                r.b0 = a;
                r.b1 = b;
                r.type = type;
                regs.push_back (r);
            };
            double pos = g0;
            auto it = std::lower_bound (displaced.begin(), displaced.end(), g0,
                                        [] (const std::pair<double, double>& d, double v) { return d.second <= v; });
            while (pos < g1)
            {
                if (it != displaced.end() && it->first < g1)
                {
                    const double a = std::max (it->first, pos), b = std::min (it->second, g1);
                    if (a > pos) push (pos, a, RegionType::Pass);
                    push (a, b, RegionType::Silent);
                    pos = b;
                    ++it;
                }
                else
                {
                    push (pos, g1, RegionType::Pass);
                    pos = g1;
                }
            }
        };

        double cursor = -kFar;
        for (std::size_t i = 0; i < plan.geoms.size(); ++i)
        {
            const auto& g = plan.geoms[i];
            double b0 = std::max (g.d0, cursor);
            if (g.d1 < b0 + 1.0) continue; // hidden behind the previous note
            if (b0 > cursor + 0.5) addGap (cursor, b0);
            else if (! regs.empty()) b0 = cursor;
            Region r;
            r.b0 = b0;
            r.b1 = g.d1;
            r.type = g.processed ? RegionType::NoteProc : RegionType::NotePass;
            r.note = (int) i;
            regs.push_back (r);
            cursor = g.d1;
        }
        addGap (cursor, kFar);

        // Does the source hold recorded audio all over [a, b) (local samples)? Outside the source and in the
        // gaps between material ranges it is padding silence.
        const double numFrames = double (plan.p.numFrames);
        const auto hasAudio = [&] (double a, double b)
        {
            if (a < -0.5 || b > numFrames + 0.5) return false;
            if (material == nullptr || material->empty()) return true;
            for (const auto& m : *material)
                if (m.start * fs <= a + 0.5 && b - 0.5 <= m.end * fs) return true;
            return false;
        };
        const auto isNote = [&] (std::size_t r) { return regs[r].type == RegionType::NotePass || regs[r].type == RegionType::NoteProc; };
        // Does region `other` play the source that continues note region r's source across their shared edge?
        const auto continues = [&] (std::size_t r, std::size_t other)
        {
            const auto& g = plan.geoms[(std::size_t) regs[r].note];
            const bool after = other > r;
            if (regs[other].type == RegionType::Pass) return std::abs (after ? g.s1 - g.d1 : g.s0 - g.d0) < 0.01;
            if (! isNote (other)) return false;
            const auto& a = plan.geoms[(std::size_t) regs[after ? r : other].note];
            const auto& b = plan.geoms[(std::size_t) regs[after ? other : r].note];
            return std::abs (b.s0 - a.s1) < 0.01 && std::abs (b.d0 - a.d1) < 0.01;
        };
        // Is what region q plays for `len` samples past (forward) or before its edge at b recorded audio that
        // was not taken elsewhere? (A note continues its source at original speed beyond its ends.)
        const auto cleanContinuation = [&] (std::size_t q, bool forward, double b, double len)
        {
            double s = b;
            if (isNote (q))
            {
                const auto& g = plan.geoms[(std::size_t) regs[q].note];
                s = forward ? g.s1 + (b - g.d1) : g.s0 + (b - g.d0);
            }
            const double a = forward ? s : s - len, e = forward ? s + len : s;
            if (! hasAudio (a, e)) return false;
            for (const auto& d : displaced)
                if (d.first < e - 0.5 && d.second > a + 0.5) return false;
            return true;
        };

        const double maxH = kCrossfade * fs;
        regs.front().inA = regs.front().inB = regs.front().b0;
        regs.back().outA = regs.back().outB = regs.back().b1;
        for (std::size_t r = 0; r + 1 < regs.size(); ++r)
        {
            double h = std::min ({ maxH, 0.5 * (regs[r].b1 - regs[r].b0), 0.5 * (regs[r + 1].b1 - regs[r + 1].b0) });
            if (h < 0.5) h = 0.0;
            // The fade is centred on the boundary, except next to a silenced gap: there it lies wholly in the
            // neighbour, so that nothing of the audio that was taken away is heard.
            double centre = regs[r].b1;
            if (regs[r].type == RegionType::Silent && regs[r + 1].type != RegionType::Silent) centre += h;
            if (regs[r + 1].type == RegionType::Silent && regs[r].type != RegionType::Silent) centre -= h;
            regs[r].outA = regs[r + 1].inA = centre - h;
            regs[r].outB = regs[r + 1].inB = centre + h;
            if (h == 0.0 || regs[r].type == RegionType::Silent || regs[r + 1].type == RegionType::Silent) continue;

            // A note whose source has no audio beyond its edge would read silence in the half of the fade that
            // lies outside it, and so start (end) at half its level with a step, unless its neighbour plays the
            // very source that continues there. Its fade lies wholly inside it instead.
            const double b = regs[r].b1;
            bool insideNext = false, insidePrev = false;
            if (isNote (r + 1) && ! continues (r + 1, r))
            {
                const auto& g = plan.geoms[(std::size_t) regs[r + 1].note];
                insideNext = std::abs (b - g.d0) < 1.0 && ! hasAudio (g.s0 - h, g.s0); // (else it starts inside its slice)
            }
            if (isNote (r) && ! continues (r, r + 1))
            {
                const auto& g = plan.geoms[(std::size_t) regs[r].note];
                insidePrev = ! hasAudio (g.s1, g.s1 + h);
            }
            if (insideNext)
            {
                regs[r + 1].inA = b;
                regs[r + 1].inB = b + 2.0 * h;
            }
            if (insidePrev)
            {
                regs[r].outA = b - 2.0 * h;
                regs[r].outB = b;
            }
            // Only one side fades inside: the other shares that fade and plays its own continuation across the
            // edge for 2h. Unless that continuation is audio taken elsewhere or no audio, the other side fades
            // inside itself too, so that neither leaks.
            if (insideNext != insidePrev && ! cleanContinuation (insideNext ? r : r + 1, insideNext, b, 2.0 * h))
            {
                regs[r + 1].inA = b;
                regs[r + 1].inB = b + 2.0 * h;
                regs[r].outA = b - 2.0 * h;
                regs[r].outB = b;
            }
            else if (insideNext != insidePrev)
            {
                const double a = insideNext ? b : b - 2.0 * h;
                regs[r].outA = regs[r + 1].inA = a;
                regs[r].outB = regs[r + 1].inB = a + 2.0 * h;
            }
        }

        // chains of processed notes that are contiguous on the timeline and in the source
        const auto playsInPlace = [&] (std::size_t r)
        {
            return regs[r].type == RegionType::Pass || regs[r].type == RegionType::NotePass;
        };
        for (std::size_t r = 0; r < regs.size(); ++r)
        {
            if (regs[r].type != RegionType::NoteProc) continue;
            Chain c;
            c.rFirst = (int) r;
            std::size_t e = r;
            while (e + 1 < regs.size() && regs[e + 1].type == RegionType::NoteProc)
            {
                const auto& ga = plan.geoms[(std::size_t) regs[e].note];
                const auto& gb = plan.geoms[(std::size_t) regs[e + 1].note];
                if (std::abs (gb.s0 - ga.s1) > 0.01 || std::abs (gb.d0 - ga.d1) > 0.01) break;
                ++e;
            }
            c.rLast = (int) e;
            const auto& gf = plan.geoms[(std::size_t) regs[r].note];
            const auto& gl = plan.geoms[(std::size_t) regs[e].note];
            c.entryCont = r > 0 && playsInPlace (r - 1) && std::abs (gf.s0 - gf.d0) < 0.01 && std::abs (regs[r].b0 - gf.d0) < 0.01;
            c.exitCont = e + 1 < regs.size() && playsInPlace (e + 1) && std::abs (gl.s1 - gl.d1) < 0.01;
            for (std::size_t k = r; k <= e; ++k) regs[k].chain = (int) plan.chains.size();
            plan.chains.push_back (std::move (c));
            r = e;
        }
    }

    // ---- time map --------------------------------------------------------------------------------

    double segForward (const PreparedSource& p, const Seg& g, double s)
    {
        return g.d0 + g.a * (s - g.s0) + (g.b != 0.0 ? g.b * (p.stretchIntegral (s) - g.w0) : 0.0);
    }

    double segInverse (const PreparedSource& p, const Seg& g, double u)
    {
        if (g.b == 0.0) return g.s0 + (u - g.d0) / g.a;
        const double hop = double (p.envHop);
        i64 lo = (i64) std::floor (g.s0 / hop), hi = (i64) std::floor (g.s1 / hop);
        while (lo < hi) // last cell boundary at or before the answer
        {
            const i64 mid = lo + (hi - lo + 1) / 2;
            if (segForward (p, g, double (mid) * hop) <= u) lo = mid;
            else hi = mid - 1;
        }
        const double base = std::max (g.s0, double (lo) * hop);
        const double slope = std::max (1.0e-6, g.a + g.b * double (p.stretchAtCell (lo)));
        return std::clamp (base + (u - segForward (p, g, base)) / slope, g.s0, g.s1);
    }

    void buildSegs (const Plan& plan, const Geom& g, double offset, std::vector<Seg>& segs)
    {
        const double fs = plan.fs;
        std::vector<std::pair<double, double>> pts; // (source, timeline) in samples
        pts.emplace_back (g.s0, g.d0);
        if (! g.identity)
            for (const auto& h : g.n->timeHandles)
            {
                const double hs = h.srcTime * fs, hd = (h.dstTime - offset) * fs;
                if (hs > pts.back().first && hd > pts.back().second && hs < g.s1 && hd < g.d1) pts.emplace_back (hs, hd);
            }
        pts.emplace_back (g.s1, g.d1);

        for (std::size_t i = 1; i < pts.size(); ++i)
        {
            Seg s;
            s.s0 = pts[i - 1].first;
            s.s1 = pts[i].first;
            s.d0 = pts[i - 1].second;
            s.d1 = pts[i].second;
            const double ls = s.s1 - s.s0, ld = s.d1 - s.d0;
            const double ratio = ld / ls;
            s.a = ratio;
            if (std::abs (ld - ls) < 1.0e-3)
                s.a = 1.0;
            else
            {
                // keep transients at their original speed and let the rest take up the difference,
                // within limits on how much harder the rest may be stretched
                s.w0 = plan.p.stretchIntegral (s.s0);
                const double e = (plan.p.stretchIntegral (s.s1) - s.w0) / ls; // mean stretch weight
                if (e > 0.02 && e < 0.999)
                {
                    double a = 1.0;
                    const double rest = std::clamp (1.0 + (ratio - 1.0) / e, ratio / 1.6, ratio * 1.6);
                    a = (ratio - rest * e) / (1.0 - e);
                    a = std::clamp (a, 0.25 * ratio, 4.0 * ratio);
                    s.a = a;
                    s.b = (ratio - a) / e;
                    if (std::abs (s.b) < 1.0e-9) s.b = 0.0;
                }
            }
            segs.push_back (s);
        }
    }

    /** Source position a note plays at local time u, clamped to its slice. */
    double noteSrc (const Plan& plan, const ChainNote& cn, double u)
    {
        const auto& g = plan.geoms[(std::size_t) cn.geom];
        if (u <= g.d0) return g.s0;
        if (u >= g.d1) return g.s1;
        for (const auto& s : cn.segs)
            if (u <= s.d1) return segInverse (plan.p, s, u);
        return g.s1;
    }

    int chainNoteAt (const Plan& plan, const Chain& c, double u)
    {
        int lo = 0, hi = (int) c.notes.size() - 1;
        while (lo < hi)
        {
            const int mid = (lo + hi + 1) / 2;
            if (plan.geoms[(std::size_t) c.notes[(std::size_t) mid].geom].d0 <= u) lo = mid;
            else hi = mid - 1;
        }
        return lo;
    }

    /** Source position the chain plays at local time u; continues at original speed beyond its ends. */
    double chainSrc (const Plan& plan, const Chain& c, double u)
    {
        if (u <= c.d0) return c.s0 + (u - c.d0);
        if (u >= c.d1) return c.s1 + (u - c.d1);
        return noteSrc (plan, c.notes[(std::size_t) chainNoteAt (plan, c, u)], u);
    }

    /** Local time at which the chain's last note plays source position s. */
    double chainDstNearEnd (const Plan& plan, const Chain& c, double s)
    {
        if (s >= c.s1) return c.d1 + (s - c.s1);
        const auto& cn = c.notes.back();
        const auto& g = plan.geoms[(std::size_t) cn.geom];
        if (s <= g.s0) return g.d0 - (g.s0 - s);
        for (const auto& seg : cn.segs)
            if (s <= seg.s1) return segForward (plan.p, seg, s);
        return c.d1;
    }

    // ---- pitch and formant ratios along a chain ------------------------------------------------------

    void noteRatio (const Plan& plan, const Chain& c, int k, double u, double& rho, double& lam)
    {
        const auto& cn = c.notes[(std::size_t) k];
        lam = cn.logAlpha;
        rho = 0.0;
        if (! cn.pitchEdit) return;
        const auto& n = *plan.geoms[(std::size_t) cn.geom].n;
        const double t = noteSrc (plan, cn, u) / plan.fs;
        rho = double (editedPitchAtSrcTime (n, cn.curve, t) - originalPitchAtSrcTime (n, cn.curve, t)) / 12.0;
    }

    /** Pitch shift (rho) and formant shift (lam) in octaves at local time u, blended across note boundaries. */
    void chainRatio (const Plan& plan, const Chain& c, double u, double& rho, double& lam)
    {
        const int count = (int) c.notes.size();
        const int i = chainNoteAt (plan, c, u);
        const auto& g = plan.geoms[(std::size_t) c.notes[(std::size_t) i].geom];
        const double len = g.d1 - g.d0;
        noteRatio (plan, c, i, u, rho, lam);

        const double blend = kBlend * plan.fs;
        if (i > 0)
        {
            const auto& gp = plan.geoms[(std::size_t) c.notes[(std::size_t) i - 1].geom];
            const double t = std::min ({ blend, 0.5 * len, 0.5 * (gp.d1 - gp.d0) });
            if (u < g.d0 + t)
            {
                double r0, l0;
                noteRatio (plan, c, i - 1, u, r0, l0);
                const double x = smooth01 ((u - (g.d0 - t)) / (2.0 * t));
                rho = r0 + x * (rho - r0);
                lam = l0 + x * (lam - l0);
            }
        }
        if (i + 1 < count)
        {
            const auto& gn = plan.geoms[(std::size_t) c.notes[(std::size_t) i + 1].geom];
            const double t = std::min ({ blend, 0.5 * len, 0.5 * (gn.d1 - gn.d0) });
            if (u > g.d1 - t)
            {
                double r1, l1;
                noteRatio (plan, c, i + 1, u, r1, l1);
                const double x = smooth01 ((u - (g.d1 - t)) / (2.0 * t));
                rho = rho + x * (r1 - rho);
                lam = lam + x * (l1 - lam);
            }
        }
        const double ramp = std::min (kEdgeRamp * plan.fs, 0.5 * (c.d1 - c.d0));
        if (c.entryRamp)
        {
            const double x = smooth01 ((u - c.d0) / ramp);
            rho *= x;
            lam *= x;
        }
        if (c.exitRamp)
        {
            const double x = smooth01 ((c.d1 - u) / ramp);
            rho *= x;
            lam *= x;
        }
    }

    // ---- chain construction: time maps, pitch curves, synthesis marks -----------------------------------

    void buildChain (const Plan& plan, Chain& c, double offset)
    {
        const auto& p = plan.p;
        for (int r = c.rFirst; r <= c.rLast; ++r)
        {
            ChainNote cn;
            cn.geom = plan.regs[(std::size_t) r].note;
            const auto& g = plan.geoms[(std::size_t) cn.geom];
            const auto& n = *g.n;
            buildSegs (plan, g, offset, cn.segs);
            if (n.kind == NoteKind::Pitched)
            {
                cn.pitchEdit = n.pitchShift != 0.0f || n.pitchModulation != 1.0f || n.pitchDrift != 1.0f;
                cn.logAlpha = double (n.formantShift) / 12.0;
                if (cn.pitchEdit && p.pitch != nullptr && (n.pitchModulation != 1.0f || n.pitchDrift != 1.0f))
                    cn.curve = computeNotePitchCurve (*p.pitch, n);
            }
            c.notes.push_back (std::move (cn));
        }
        const auto& gf = plan.geoms[(std::size_t) c.notes.front().geom];
        const auto& gl = plan.geoms[(std::size_t) c.notes.back().geom];
        c.d0 = gf.d0;
        c.s0 = gf.s0;
        c.d1 = gl.d1;
        c.s1 = gl.s1;

        // Where the chain meets untouched audio in the middle of voiced sound, its pitch and formant shift
        // start (end) at zero. At a consonant, a pause or the very first periods of a vowel there is nothing
        // to keep continuous, and a ramp would be heard as a scoop.
        const auto voicedAt = [&] (double s)
        {
            const std::size_t iv = p.intervalAt (s);
            return p.markKind[iv] == MarkKind::Voiced && p.markKind[iv + 1] == MarkKind::Voiced;
        };
        c.entryRamp = c.entryCont && voicedAt (c.s0 - 0.003 * plan.fs) && voicedAt (c.s0 - 0.040 * plan.fs);
        c.exitRamp = c.exitCont && voicedAt (c.s1 + 0.003 * plan.fs) && voicedAt (c.s1 + 0.040 * plan.fs);

        // Output period at u: the source period there, divided by the pitch ratio where the source is voiced.
        const auto step = [&] (double u)
        {
            const double s = chainSrc (plan, c, u);
            const std::size_t iv = p.intervalAt (s + 1.0e-3);
            const double period = p.marks[iv + 1] - p.marks[iv];
            double r = 1.0;
            if (p.markKind[iv] == MarkKind::Voiced && p.markKind[iv + 1] == MarkKind::Voiced)
            {
                double rho, lam;
                chainRatio (plan, c, u, rho, lam);
                r = std::clamp (std::exp2 (rho), 0.25, 4.0);
            }
            return std::max (4.0, period / r);
        };

        const double margin = kMargin * plan.fs + p.maxInterval;
        const double end = c.d1 + margin;
        {
            // start on an analysis mark, so that a chain entered from audio playing in place is in phase with it
            const double u0 = c.d0 - margin;
            const double sA = chainSrc (plan, c, u0);
            const std::size_t iv = p.intervalAt (sA);
            const double m = p.marks[iv + 1] >= sA ? p.marks[iv + 1] : sA;
            for (double u = u0 + (m - sA); u < end; u += step (u)) c.um.push_back (u);
        }

        // Leaving into audio that plays in place: nudge the last marks so they land on analysis marks again.
        if (c.exitCont && c.um.size() > 4)
        {
            const auto it = std::upper_bound (c.um.begin(), c.um.end(), c.d1);
            if (it != c.um.begin())
            {
                const auto k = (std::size_t) (it - c.um.begin()) - 1;
                const double uk = c.um[k];
                const double sk = chainSrc (plan, c, uk);
                const std::size_t iv = p.intervalAt (sk + 1.0e-3);
                const double m0 = p.marks[iv], m1 = p.marks[iv + 1];
                const double target = chainDstNearEnd (plan, c, sk - m0 <= m1 - sk ? m0 : m1);
                const double delta = target - uk;
                const double from = std::max (c.d0, c.d1 - kLock * plan.fs);
                const double span = uk - from;
                if (std::abs (delta) > 1.0e-6 && span > 6.0 * std::abs (delta))
                {
                    for (std::size_t i = 0; i <= k; ++i)
                        if (c.um[i] > from) c.um[i] += delta * smooth01 ((c.um[i] - from) / span);
                    c.um.resize (k + 1);
                    for (double u = c.um[k] + step (c.um[k]); u < end; u += step (u)) c.um.push_back (u);
                }
            }
        }
        c.built = true;
    }

    inline double hash01 (std::uint64_t k)
    {
        k += 0x9e3779b97f4a7c15ull;
        k = (k ^ (k >> 30)) * 0xbf58476d1ce4e5b9ull;
        k = (k ^ (k >> 27)) * 0x94d049bb133111ebull;
        k ^= k >> 31;
        return double (k >> 11) * (1.0 / 9007199254740992.0);
    }

    /** Grains for the synthesis marks k0..k1 (inclusive). */
    void makeGrains (const Plan& plan, const Chain& c, std::size_t k0, std::size_t k1, std::vector<Grain>& grains)
    {
        const auto& p = plan.p;
        const auto& um = c.um;
        const std::size_t count = k1 - k0 + 1;
        grains.assign (count, Grain {});
        std::vector<double> src (count + 1);
        for (std::size_t i = 0; i <= count; ++i)
            src[i] = k0 + i < um.size() ? chainSrc (plan, c, um[k0 + i]) : src[i - 1] + (um[k0 + i - 1] - um[k0 + i - 2]);

        for (std::size_t i = 0; i < count; ++i)
        {
            const std::size_t k = k0 + i;
            auto& g = grains[i];
            g.u = um[k];
            const double s = src[i];
            const std::size_t iv = p.intervalAt (s + 1.0e-3);
            const std::size_t last = p.marks.size() - 1;
            std::size_t m = (s - p.marks[iv] <= p.marks[iv + 1] - s) ? iv : iv + 1;
            m = std::clamp<std::size_t> (m, 1, last - 1);

            double rho, lam;
            chainRatio (plan, c, g.u, rho, lam);
            g.alpha = std::clamp (std::exp2 (lam), 0.25, 4.0);
            if (std::abs (g.alpha - 1.0) < 1.0e-9) g.alpha = 1.0;

            const double prev = k > 0 ? um[k] - um[k - 1] : um[k + 1] - um[k];
            const double next = k + 1 < um.size() ? um[k + 1] - um[k] : prev;
            if (p.markKind[m] == MarkKind::Noise)
            {
                // unpitched: take the grain from where the time map points, a little scattered when the
                // material is stretched or squeezed so that repeated grains do not turn into a buzz
                g.noise = true;
                g.L = prev;
                g.R = next;
                const double slope = (src[i + 1] - s) / next;
                const double scatter = 0.5 * next * std::min (1.0, 4.0 * std::abs (slope - 1.0));
                g.c = s + (scatter > 0.01 ? (hash01 (k) - 0.5) * 2.0 * scatter : 0.0);
            }
            else
            {
                g.c = p.marks[m];
                g.L = (p.marks[m] - p.marks[m - 1]) / g.alpha;
                g.R = (p.marks[m + 1] - p.marks[m]) / g.alpha;
                g.gain = float (g.alpha); // a grain read faster is shorter; keep its weight (level is matched later)
            }
        }
        for (std::size_t i = 0; i + 1 < count; ++i)
        {
            auto& a = grains[i];
            auto& b = grains[i + 1];
            const bool coherent = ! (a.noise && b.noise)
                || (a.alpha == 1.0 && b.alpha == 1.0 && std::abs ((b.c - a.c) - (b.u - a.u)) < 0.5);
            a.cohR = coherent;
            b.cohL = coherent;
        }
    }

    /** Adds one windowed grain to buf (one vector per channel covering local samples [ca, cb)). */
    void addGrain (const PreparedSource& p, const Grain& g, i64 ca, i64 cb, std::vector<std::vector<float>>& buf, std::vector<float>& win)
    {
        i64 n0 = (i64) std::ceil (g.u - g.L), n1 = (i64) std::floor (g.u + g.R);
        n0 = std::max (n0, ca);
        n1 = std::min (n1, cb - 1);
        if (n0 > n1) return;
        const auto len = (std::size_t) (n1 - n0 + 1);
        win.resize (len);
        for (std::size_t i = 0; i < len; ++i)
        {
            const double tau = double (n0 + (i64) i) - g.u;
            const double x = tau < 0.0 ? -tau / g.L : tau / g.R;
            const bool coherent = tau < 0.0 ? g.cohL : g.cohR;
            win[i] = x >= 1.0 ? 0.0f : g.gain * float (coherent ? 0.5 + 0.5 * std::cos (kPi * x) : std::cos (0.5 * kPi * x));
        }

        const i64 total = p.numFrames;
        const auto& kernel = Kernel::get();
        constexpr int taps = Kernel::taps, before = Kernel::before;

        if (g.alpha == 1.0)
        {
            const double off = g.c - g.u; // source position = output position + off
            i64 i0 = (i64) std::floor (off);
            double frac = off - double (i0);
            if (frac > 1.0 - 1.0e-6) { ++i0; frac = 0.0; }
            const i64 base = n0 + i0; // source index for the first output sample

            if (frac < 1.0e-6)
            {
                const i64 a = std::max<i64> (0, -base), b = std::min<i64> ((i64) len, total - base);
                for (std::size_t ch = 0; ch < buf.size(); ++ch)
                {
                    const float* src = p.audio->channels[ch].data() + base;
                    float* dst = buf[ch].data() + (n0 - ca);
                    for (i64 i = a; i < b; ++i) dst[i] += win[(std::size_t) i] * src[i];
                }
                return;
            }
            float coef[taps];
            kernel.coefficients (frac, coef);
            const bool inside = base - before >= 0 && base + (i64) len - 1 + (taps - before) <= total;
            for (std::size_t ch = 0; ch < buf.size(); ++ch)
            {
                const float* data = p.audio->channels[ch].data();
                float* dst = buf[ch].data() + (n0 - ca);
                if (inside)
                {
                    const float* src = data + base - before;
                    for (std::size_t i = 0; i < len; ++i)
                    {
                        float acc = 0.0f;
                        for (int j = 0; j < taps; ++j) acc += coef[j] * src[i + (std::size_t) j];
                        dst[i] += win[i] * acc;
                    }
                }
                else
                {
                    for (std::size_t i = 0; i < len; ++i)
                    {
                        float acc = 0.0f;
                        for (int j = 0; j < taps; ++j)
                        {
                            const i64 idx = base - before + (i64) i + j;
                            if (idx >= 0 && idx < total) acc += coef[j] * data[idx];
                        }
                        dst[i] += win[i] * acc;
                    }
                }
            }
            return;
        }

        // formant shift: the grain is read at a different speed
        float coef[taps];
        for (std::size_t i = 0; i < len; ++i)
        {
            if (win[i] == 0.0f) continue;
            const double pos = g.c + g.alpha * (double (n0 + (i64) i) - g.u);
            const i64 i0 = (i64) std::floor (pos);
            kernel.coefficients (pos - double (i0), coef);
            const i64 first = i0 - before;
            const bool inside = first >= 0 && first + taps <= total;
            for (std::size_t ch = 0; ch < buf.size(); ++ch)
            {
                const float* data = p.audio->channels[ch].data();
                float acc = 0.0f;
                if (inside)
                    for (int j = 0; j < taps; ++j) acc += coef[j] * data[first + j];
                else
                    for (int j = 0; j < taps; ++j)
                        if (first + j >= 0 && first + j < total) acc += coef[j] * data[first + j];
                buf[ch][(std::size_t) (n0 - ca) + i] += win[i] * acc;
            }
        }
    }

    bool overlapAdd (const Plan& plan, const Chain& c, i64 ca, i64 cb, std::vector<std::vector<float>>& buf, const std::function<bool()>& shouldCancel)
    {
        const auto& um = c.um;
        if (um.size() < 2) return true;
        // a grain reaches at most one analysis interval, lengthened by a downward formant shift (x4 at most)
        const double reach = 4.0 * plan.p.maxInterval + 2.0;
        const auto lo = std::lower_bound (um.begin(), um.end(), double (ca) - reach);
        const auto hi = std::upper_bound (um.begin(), um.end(), double (cb) + reach);
        if (lo == hi) return true;
        std::size_t k0 = (std::size_t) (lo - um.begin()), k1 = (std::size_t) (hi - um.begin()) - 1;
        // one extra grain on each side so the window shapes of the first and last used grain are right
        if (k0 > 0) --k0;
        if (k1 + 1 < um.size()) ++k1;

        std::vector<Grain> grains;
        makeGrains (plan, c, k0, k1, grains);
        std::vector<float> win;
        for (std::size_t i = 0; i < grains.size(); ++i)
        {
            if ((i & 127) == 127 && shouldCancel && shouldCancel()) return false;
            addGrain (plan.p, grains[i], ca, cb, buf, win);
        }
        return true;
    }

    /** Renders local samples [ca, cb) of a chain into buf (one vector per channel, zeroed, of that length).

        Overlap-add at a new grain spacing does not keep the level: how the partials of neighbouring
        grains add up depends on the voice and on the shift. So the result is matched to the level the
        source has at the same place, in blocks on a fixed grid (so that it does not depend on the range). */
    bool synthChain (const Plan& plan, const Chain& c, i64 ca, i64 cb, std::vector<std::vector<float>>& buf, const std::function<bool()>& shouldCancel)
    {
        constexpr i64 block = 1024;
        const std::size_t numCh = buf.size();
        // sample j lies between the centres of blocks q and q + 1; their gains are smoothed over one more block each side
        const i64 qFirst = floorDiv (2 * ca - block, 2 * block) - 1;
        const i64 qLast = floorDiv (2 * (cb - 1) - block, 2 * block) + 2;
        const i64 ea = qFirst * block, eb = (qLast + 1) * block;
        std::vector<std::vector<float>> ext (numCh, std::vector<float> ((std::size_t) (eb - ea), 0.0f));
        if (! overlapAdd (plan, c, ea, eb, ext, shouldCancel)) return false;

        const auto& p = plan.p;
        const auto count = (std::size_t) (qLast - qFirst + 1);
        std::vector<double> raw (count, 1.0);
        for (std::size_t b = 0; b < count; ++b)
        {
            const i64 start = ea + (i64) b * block;
            double e = 0.0;
            for (std::size_t ch = 0; ch < numCh; ++ch)
            {
                const float* x = ext[ch].data() + (std::size_t) b * (std::size_t) block;
                for (i64 i = 0; i < block; ++i) e += double (x[i]) * double (x[i]);
            }
            const double outPower = e / double (numCh) / double (block);
            const double s0 = chainSrc (plan, c, double (start)), s1 = chainSrc (plan, c, double (start + block));
            if (s1 - s0 < 8.0 || outPower < 1.0e-12) continue;
            const double srcPower = (p.powerIntegral (s1) - p.powerIntegral (s0)) / (s1 - s0);
            if (srcPower < 1.0e-12) continue;
            double g = std::clamp (std::sqrt (srcPower / outPower), 0.5, 2.0);
            // leave small differences alone: unchanged audio must stay exactly as it is
            g = g > 1.0 ? 1.0 + std::max (0.0, g - 1.03) : 1.0 - std::max (0.0, 0.97 - g);
            raw[b] = g;
        }
        const auto smoothed = [&] (i64 q)
        {
            const auto i = (std::size_t) (q - qFirst);
            return 0.25 * raw[i - 1] + 0.5 * raw[i] + 0.25 * raw[i + 1];
        };
        i64 q = std::numeric_limits<i64>::min();
        double g0 = 1.0, g1 = 1.0;
        for (i64 j = ca; j < cb; ++j)
        {
            const i64 qj = floorDiv (2 * j - block, 2 * block);
            if (qj != q)
            {
                q = qj;
                g0 = smoothed (q);
                g1 = smoothed (q + 1);
            }
            const double x = (double (j) - (double (q) + 0.5) * double (block)) / double (block);
            const float g = float (g0 + (g1 - g0) * x);
            for (std::size_t ch = 0; ch < numCh; ++ch) buf[ch][(std::size_t) (j - ca)] = g * ext[ch][(std::size_t) (j - ea)];
        }
        return true;
    }

    // ---- level ------------------------------------------------------------------------------------

    void buildAttack (Plan& plan, std::size_t gi)
    {
        auto& table = plan.attack[gi];
        table.built = true;
        const auto& g = plan.geoms[gi];
        const auto& p = plan.p;
        const double hop = double (p.envHop);
        const double span = std::min (0.15 * plan.fs, 0.5 * (g.s1 - g.s0));
        const int cells = std::max (2, (int) std::ceil (span / hop) + 1);
        std::vector<float> env ((std::size_t) cells);
        float peak = 0.0f;
        for (int i = 0; i < cells; ++i)
        {
            env[(std::size_t) i] = p.envAt (g.s0 + double (i) * hop);
            peak = std::max (peak, env[(std::size_t) i]);
        }
        table.gain.assign ((std::size_t) cells, 1.0f);
        if (peak < 1.0e-7f) return;
        // raise (faster) or lower (slower) the part of the envelope that is still on its way up
        const double exponent = std::exp2 (-1.6 * std::clamp (double (g.n->attackSpeed), -1.0, 1.0)) - 1.0;
        float running = 0.0f;
        for (int i = 0; i < cells; ++i)
        {
            running = std::max (running, env[(std::size_t) i]);
            const double level = std::clamp (double (running / peak), 1.0e-3, 1.0);
            const double shaped = std::clamp (std::pow (level, exponent), 0.05, 8.0);
            const double x = double (i) / double (cells - 1);
            const double keep = x < 0.6 ? 1.0 : 1.0 - smooth01 ((x - 0.6) / 0.4);
            table.gain[(std::size_t) i] = float (1.0 + (shaped - 1.0) * keep);
        }
    }

    float attackGainAt (const Plan& plan, std::size_t gi, double s)
    {
        const auto& table = plan.attack[gi].gain;
        const double x = (s - plan.geoms[gi].s0) / double (plan.p.envHop);
        if (x <= 0.0) return table.front();
        if (x >= double (table.size() - 1)) return 1.0f;
        const auto i = (std::size_t) x;
        const float a = float (x - double (i));
        return table[i] * (1.0f - a) + table[i + 1] * a;
    }


    // ---- rendering on the local grid -------------------------------------------------------------------

    /** Renders local samples [j0, j1) into out[ch][outOffset ...]. */
    bool renderLocal (Plan& plan, double offset, i64 j0, i64 j1, std::vector<std::vector<float>>& out, std::size_t outOffset,
                      const std::function<bool()>& shouldCancel)
    {
        const auto& p = plan.p;
        const auto& regs = plan.regs;
        const auto n = (std::size_t) (j1 - j0);
        const std::size_t numCh = out.size();
        const double fs = plan.fs;

        std::vector<float> direct (n, 0.0f); // gain of the source playing in place
        struct ChainGain
        {
            int chain = -1;
            i64 lo = 0, hi = 0;
            std::vector<float> gain;
        };
        std::vector<ChainGain> chainGains;

        // first region whose support reaches j0
        const double maxH = 2.0 * kCrossfade * fs + 1.0;
        std::size_t r = (std::size_t) (std::lower_bound (regs.begin(), regs.end(), double (j0) - maxH,
                                                         [] (const Region& a, double v) { return a.b1 < v; }) - regs.begin());
        for (; r < regs.size() && regs[r].b0 - maxH < double (j1); ++r)
        {
            const auto& reg = regs[r];
            if (reg.type == RegionType::Silent) continue;
            const i64 ja = std::max (j0, (i64) std::ceil (reg.inA));
            const i64 jb = std::min (j1, (i64) std::ceil (reg.outB));
            if (ja >= jb) continue;

            float* dst = direct.data();
            if (reg.type == RegionType::NoteProc)
            {
                auto it = std::find_if (chainGains.begin(), chainGains.end(), [&] (const ChainGain& c) { return c.chain == reg.chain; });
                if (it == chainGains.end())
                {
                    chainGains.push_back ({ reg.chain, ja, jb, std::vector<float> (n, 0.0f) });
                    it = chainGains.end() - 1;
                }
                it->lo = std::min (it->lo, ja);
                it->hi = std::max (it->hi, jb);
                dst = it->gain.data();
                auto& chain = plan.chains[(std::size_t) reg.chain];
                if (! chain.built) buildChain (plan, chain, offset);
            }

            const Geom* g = reg.note >= 0 ? &plan.geoms[(std::size_t) reg.note] : nullptr;
            const float base = g != nullptr ? g->gain : 1.0f;
            if (base == 0.0f) continue;
            const bool shaped = g != nullptr && g->shaped;
            const double fadeIn = shaped ? double (g->n->fadeIn) * fs : 0.0;
            const double fadeOut = shaped ? double (g->n->fadeOut) * fs : 0.0;
            const bool attack = shaped && g->n->attackSpeed != 0.0f;
            const ChainNote* cn = nullptr;
            if (attack)
            {
                if (! plan.attack[(std::size_t) reg.note].built) buildAttack (plan, (std::size_t) reg.note);
                if (reg.type == RegionType::NoteProc)
                    cn = &plan.chains[(std::size_t) reg.chain].notes[(std::size_t) ((int) r - plan.chains[(std::size_t) reg.chain].rFirst)];
            }
            constexpr i64 grid = 16;
            i64 cell = std::numeric_limits<i64>::min();
            float att0 = 1.0f, att1 = 1.0f;

            const double inLen = reg.inB - reg.inA, outLen = reg.outB - reg.outA;
            for (i64 j = ja; j < jb; ++j)
            {
                const double t = double (j);
                double w = 1.0;
                if (t < reg.inB) w = smooth01 ((t - reg.inA) / inLen); // (a fade of zero length never gets here)
                if (t > reg.outA) w *= 1.0 - smooth01 ((t - reg.outA) / outLen);

                if (shaped)
                {
                    if (fadeIn > 0.0) w *= smooth01 ((t - g->d0) / fadeIn);
                    if (fadeOut > 0.0) w *= smooth01 ((g->d1 - t) / fadeOut);
                    if (attack)
                    {
                        const i64 q = floorDiv (j, grid);
                        if (q != cell)
                        {
                            cell = q;
                            const auto at = [&] (i64 pos)
                            {
                                const double s = cn != nullptr ? noteSrc (plan, *cn, double (pos)) : std::clamp (double (pos), g->s0, g->s1);
                                return attackGainAt (plan, (std::size_t) reg.note, s);
                            };
                            att0 = at (q * grid);
                            att1 = at ((q + 1) * grid);
                        }
                        w *= double (att0 + (att1 - att0) * float (j - q * grid) / float (grid));
                    }
                }
                dst[j - j0] += float (w) * base;
            }
        }
        if (shouldCancel && shouldCancel()) return false;

        // source in place
        {
            const i64 a = std::max<i64> (j0, 0), b = std::min (j1, p.numFrames);
            for (std::size_t ch = 0; ch < numCh; ++ch)
            {
                float* o = out[ch].data() + outOffset;
                const float* src = p.audio->channels[ch].data();
                for (i64 j = a; j < b; ++j)
                {
                    const float d = direct[(std::size_t) (j - j0)];
                    o[j - j0] = std::abs (d - 1.0f) < 1.0e-6f ? src[j] : d * src[j];
                }
            }
        }

        // resynthesised chains
        std::vector<std::vector<float>> buf (numCh);
        for (const auto& cg : chainGains)
        {
            // trim to where the chain is audible
            i64 lo = cg.lo, hi = cg.hi;
            while (lo < hi && cg.gain[(std::size_t) (lo - j0)] == 0.0f) ++lo;
            while (hi > lo && cg.gain[(std::size_t) (hi - 1 - j0)] == 0.0f) --hi;
            if (lo >= hi) continue;
            for (auto& b : buf) b.assign ((std::size_t) (hi - lo), 0.0f);
            if (! synthChain (plan, plan.chains[(std::size_t) cg.chain], lo, hi, buf, shouldCancel)) return false;
            for (std::size_t ch = 0; ch < numCh; ++ch)
            {
                float* o = out[ch].data() + outOffset + (std::size_t) (lo - j0);
                const float* gain = cg.gain.data() + (lo - j0);
                const float* b = buf[ch].data();
                for (i64 i = 0; i < hi - lo; ++i) o[i] += gain[i] * b[i];
            }
        }
        return true;
    }
} // namespace

std::vector<SourceRange> noteRuns (const std::vector<Note>& notes)
{
    // The renderer joins two notes into a chain when they meet within 0.01 samples, which is 1e-7 s at 96 kHz but
    // 1.25e-6 s at 8 kHz. A run joins notes within 0.1 ms, more than 0.01 samples at any rate above 100 Hz, so it
    // always holds the whole chain (a larger tolerance only makes runs larger, which is safe).
    constexpr double tolerance = 1.0e-4;
    std::vector<SourceRange> spans;
    spans.reserve (notes.size());
    for (const auto& n : notes)
        if (std::isfinite (n.start) && std::isfinite (n.end) && n.end >= n.start) spans.push_back ({ n.start, n.end });
    std::sort (spans.begin(), spans.end(), [] (const SourceRange& a, const SourceRange& b) { return a.start < b.start; });
    std::vector<SourceRange> runs;
    for (const auto& s : spans)
    {
        if (! runs.empty() && s.start <= runs.back().end + tolerance) runs.back().end = std::max (runs.back().end, s.end);
        else runs.push_back (s);
    }
    return runs;
}

bool renderTrack (const RenderRequest& r, std::vector<std::vector<float>>& out, const std::function<bool()>& shouldCancel)
{
    const double sr = r.sampleRate > 0.0 ? r.sampleRate : 44100.0;
    const i64 count = std::max<i64> (0, std::llround ((r.endTime - r.startTime) * sr));
    const PreparedSource* p = r.source;
    const std::size_t numCh = p != nullptr && p->audio != nullptr ? p->audio->numChannels() : 0;
    out.assign (numCh, std::vector<float> ((std::size_t) count, 0.0f));
    if (shouldCancel && shouldCancel()) return false;
    if (numCh == 0 || count == 0) return true;

    Plan plan (*p);
    buildPlan (plan, r.notes, r.removedSource, r.material, r.trackOffset);
    const double fs = plan.fs;
    const i64 k0 = std::llround (r.startTime * sr); // output samples sit on the grid k / sr of the timeline
    constexpr i64 block = 16384;

    if (std::abs (sr - fs) < 1.0e-6)
    {
        const i64 j0 = k0 - std::llround (r.trackOffset * fs);
        for (i64 done = 0; done < count; done += block)
        {
            const i64 len = std::min (block, count - done);
            if (! renderLocal (plan, r.trackOffset, j0 + done, j0 + done + len, out, (std::size_t) done, shouldCancel)) return false;
        }
        return true;
    }

    // different output rate: render on the local grid and resample with a windowed sinc
    const auto& proto = Prototype::get();
    const double cut = std::min (1.0, sr / fs);
    const i64 reach = (i64) std::ceil (double (Prototype::zeros) / cut);
    const auto posOf = [&] (i64 k) { return (double (k) / sr - r.trackOffset) * fs; };
    std::vector<std::vector<float>> local (numCh);
    for (i64 done = 0; done < count; done += block)
    {
        const i64 len = std::min (block, count - done);
        const i64 j0 = (i64) std::floor (posOf (k0 + done)) - reach;
        const i64 j1 = (i64) std::floor (posOf (k0 + done + len - 1)) + reach + 2;
        for (auto& l : local) l.assign ((std::size_t) (j1 - j0), 0.0f);
        if (! renderLocal (plan, r.trackOffset, j0, j1, local, 0, shouldCancel)) return false;

        std::vector<float> w ((std::size_t) (2 * reach + 2));
        for (i64 i = 0; i < len; ++i)
        {
            const double pos = posOf (k0 + done + i);
            const i64 centre = (i64) std::floor (pos);
            const i64 first = centre - reach + 1;
            float sum = 0.0f;
            const i64 taps = 2 * reach;
            for (i64 t = 0; t < taps; ++t)
            {
                w[(std::size_t) t] = proto.at (cut * (pos - double (first + t)));
                sum += w[(std::size_t) t];
            }
            const float norm = sum != 0.0f ? 1.0f / sum : 0.0f;
            for (std::size_t ch = 0; ch < numCh; ++ch)
            {
                const float* src = local[ch].data() + (first - j0);
                float acc = 0.0f;
                for (i64 t = 0; t < taps; ++t) acc += w[(std::size_t) t] * src[t];
                out[ch][(std::size_t) (done + i)] = acc * norm;
            }
        }
    }
    return true;
}
} // namespace vm
