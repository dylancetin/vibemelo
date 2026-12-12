// Note segmentation of a melodic pitch track.
//
//   frames -> pitched regions (short unvoiced gaps bridged) / unpitched sound / silence
//   pitched region -> split at re-articulations (level dips)
//                  -> vibrato is replaced by its centre line (midpoints of successive turning points)
//                  -> optimal piecewise-constant fit (dynamic programming; fast-moving frames weigh little,
//                     so scoops and glides do not become notes of their own)
//                  -> neighbours with nearly the same centre are joined, boundaries moved to the middle of the
//                     pitch transition, slivers merged
//   unpitched sound -> sibilant notes, or absorbed into the neighbouring pitched note
#include "AnalysisInternal.h"
#include <algorithm>
#include <cmath>

namespace vm::analysis
{
namespace
{
    // ---- tuning (seconds, semitones, dB) ----------------------------------------------------------
    constexpr double kBridgeGap = 0.035;       // unvoiced gaps up to this long inside a pitched region are bridged
    constexpr double kMinPitchedRegion = 0.03;
    constexpr double kMinNote = 0.06;          // shorter pitched fragments are merged into a neighbour
    constexpr double kMinSibilant = 0.04;
    constexpr double kMaxJoinedSilence = 0.08; // silences up to this long inside a phrase do not separate notes
    constexpr float kDipDb = 6.0f;             // level dip that counts as a re-articulation
    constexpr double kDipWindow = 0.15;
    constexpr double kMaxConsonant = 0.12;     // a piece between two dips shorter than this ...
    constexpr float kConsonantDb = 10.0f;      // ... and this much quieter than its neighbours is no note
    constexpr float kSplitPenalty = 0.05f;     // semitone^2 * seconds a new note has to save
    constexpr float kSlopeScale = 10.0f;       // semitones / second at which a frame's weight halves
    constexpr float kMergeCentres = 0.6f;      // adjacent segments closer than this are one note
    constexpr double kMinStable = 0.03;        // a note needs this much (nearly) steady pitch; scoops and glides have less
    constexpr long kMaxLookback = 1500;        // frames; bounds the DP cost (longer notes are re-joined afterwards)

    struct Seg
    {
        long a = 0, b = 0;    // frames [a, b)
        float centre = 0.0f;
    };

    float percentile (std::vector<float> v, double q)
    {
        if (v.empty()) return 0.0f;
        const auto k = (std::size_t) std::clamp (q * double (v.size() - 1), 0.0, double (v.size() - 1));
        std::nth_element (v.begin(), v.begin() + (long) k, v.end());
        return v[k];
    }

    std::vector<float> smooth3 (const std::vector<float>& in)
    {
        const long n = (long) in.size();
        std::vector<float> med (in), out (in);
        for (long i = 1; i + 1 < n; ++i)
        {
            const float a = in[(std::size_t) i - 1], b = in[(std::size_t) i], c = in[(std::size_t) i + 1];
            med[(std::size_t) i] = std::max (std::min (a, b), std::min (std::max (a, b), c));
        }
        for (long i = 1; i + 1 < n; ++i)
            out[(std::size_t) i] = (med[(std::size_t) i - 1] + med[(std::size_t) i] + med[(std::size_t) i + 1]) / 3.0f;
        if (n > 0) { out[0] = med[0]; out[(std::size_t) n - 1] = med[(std::size_t) n - 1]; }
        return out;
    }

    /** Replaces vibrato cycles by their centre line. */
    std::vector<float> removeVibrato (const std::vector<float>& y, double hop)
    {
        const long n = (long) y.size();
        std::vector<float> z (y);
        if (n < 8) return z;

        // turning points (zig-zag with a small reversal threshold)
        constexpr float kReversal = 0.1f;
        std::vector<long> tp;
        {
            int dir = 0;
            long maxI = 0, minI = 0;
            for (long i = 1; i < n; ++i)
            {
                const float v = y[(std::size_t) i];
                if (dir >= 0 && v > y[(std::size_t) maxI]) maxI = i;
                if (dir <= 0 && v < y[(std::size_t) minI]) minI = i;
                if (dir >= 0 && y[(std::size_t) maxI] - v >= kReversal)
                {
                    tp.push_back (maxI);
                    dir = -1;
                    minI = i;
                }
                else if (dir <= 0 && v - y[(std::size_t) minI] >= kReversal)
                {
                    tp.push_back (minI);
                    dir = 1;
                    maxI = i;
                }
            }
        }
        const long numSwings = (long) tp.size() - 1;
        if (numSwings < 3) return z;

        const auto dt = [&] (long k) { return double (tp[(std::size_t) k + 1] - tp[(std::size_t) k]) * hop; };
        const auto swing = [&] (long k) { return std::abs (y[(std::size_t) tp[(std::size_t) k + 1]] - y[(std::size_t) tp[(std::size_t) k]]); };
        const auto valid = [&] (long k) { return dt (k) >= 0.04 && dt (k) <= 0.17 && swing (k) <= 2.6f; };
        const auto compatible = [&] (long k) // swing k with swing k - 1
        {
            const double rs = swing (k) / std::max (1.0e-6f, swing (k - 1)), rt = dt (k) / dt (k - 1);
            return rs >= 0.5 && rs <= 2.0 && rt >= 0.4 && rt <= 2.5;
        };

        for (long k0 = 0; k0 < numSwings;)
        {
            if (! valid (k0)) { ++k0; continue; }
            long k1 = k0;
            while (k1 + 1 < numSwings && valid (k1 + 1) && compatible (k1 + 1)) ++k1;
            if (k1 - k0 + 1 >= 3)
            {
                // midpoints of the swings k0..k1
                const auto midT = [&] (long k) { return 0.5 * double (tp[(std::size_t) k] + tp[(std::size_t) k + 1]); };
                const auto midV = [&] (long k) { return 0.5f * (y[(std::size_t) tp[(std::size_t) k]] + y[(std::size_t) tp[(std::size_t) k + 1]]); };
                // extend a quarter cycle beyond the first / last turning point, as long as the contour stays
                // within the vibrato's range there (it may just as well arrive from, or leave to, another note)
                long from = tp[(std::size_t) k0], to = tp[(std::size_t) k1 + 1];
                const long fromLimit = std::max (0L, (long) std::floor (double (from) - 0.5 * double (tp[(std::size_t) k0 + 1] - from)));
                const long toLimit = std::min (n - 1, (long) std::ceil (double (to) + 0.5 * double (to - tp[(std::size_t) k1])));
                while (from > fromLimit && std::abs (y[(std::size_t) from - 1] - midV (k0)) <= 0.6f * swing (k0)) --from;
                while (to < toLimit && std::abs (y[(std::size_t) to + 1] - midV (k1)) <= 0.6f * swing (k1)) ++to;
                long k = k0;
                for (long i = from; i <= to; ++i)
                {
                    const double t = double (i);
                    if (t <= midT (k0)) { z[(std::size_t) i] = midV (k0); continue; }
                    if (t >= midT (k1)) { z[(std::size_t) i] = midV (k1); continue; }
                    while (k < k1 && t > midT (k + 1)) ++k;
                    const double a = (t - midT (k)) / std::max (1.0e-9, midT (k + 1) - midT (k));
                    z[(std::size_t) i] = float (midV (k) * (1.0 - a) + midV (k + 1) * a);
                }
            }
            k0 = k1 + 1;
        }
        return z;
    }

    /** How much a frame says about a note's pitch, by its level relative to the loud part of the note. */
    float levelWeightOf (float rms, float loud)
    {
        return std::sqrt (std::clamp (rms / (loud + 1.0e-12f), 0.01f, 1.0f));
    }

    /** Weighted prefix sums for O(1) segment cost. */
    struct Stats
    {
        std::vector<double> w, wz, wzz;
        Stats (const std::vector<float>& z, const std::vector<float>& weight)
            : w (z.size() + 1, 0.0), wz (z.size() + 1, 0.0), wzz (z.size() + 1, 0.0)
        {
            for (std::size_t i = 0; i < z.size(); ++i)
            {
                const double wi = weight[i], zi = z[i];
                w[i + 1] = w[i] + wi;
                wz[i + 1] = wz[i] + wi * zi;
                wzz[i + 1] = wzz[i] + wi * zi * zi;
            }
        }
        double weight (long a, long b) const { return w[(std::size_t) b] - w[(std::size_t) a]; }
        double mean (long a, long b) const { return (wz[(std::size_t) b] - wz[(std::size_t) a]) / std::max (1.0e-12, weight (a, b)); }
        double cost (long a, long b) const
        {
            const double sw = weight (a, b), s = wz[(std::size_t) b] - wz[(std::size_t) a];
            return std::max (0.0, wzz[(std::size_t) b] - wzz[(std::size_t) a] - s * s / std::max (1.0e-12, sw));
        }
    };

    /** Splits the pitched frames [s, e) of contour p into notes by pitch. Appends to out. */
    void segmentByPitch (const std::vector<float>& p, const std::vector<float>& rms, long s, long e, double hop, std::vector<Seg>& out)
    {
        const long len = e - s;
        const long minLen = std::max (2L, std::lround (kMinNote / hop));
        const std::vector<float> y = smooth3 (std::vector<float> (p.begin() + s, p.begin() + e));
        const std::vector<float> z = removeVibrato (y, hop);

        // quiet frames (voiced consonants, releases) say little about the note's pitch
        const float loud = percentile (std::vector<float> (rms.begin() + s, rms.begin() + e), 0.75);
        std::vector<float> weight ((std::size_t) len, 1.0f);
        for (long i = 0; i < len; ++i)
        {
            const float levelWeight = levelWeightOf (rms[(std::size_t) (s + i)], loud);
            weight[(std::size_t) i] = levelWeight;
            const long i0 = std::max (0L, i - 2), i1 = std::min (len - 1, i + 2);
            if (i1 == i0) continue;
            const float slope = (z[(std::size_t) i1] - z[(std::size_t) i0]) / float (double (i1 - i0) * hop);
            weight[(std::size_t) i] = levelWeight / (1.0f + (slope / kSlopeScale) * (slope / kSlopeScale));
        }
        const Stats st (z, weight);
        std::vector<double> steady ((std::size_t) len + 1, 0.0); // prefix sum of the slope part of the weight
        for (long i = 0; i < len; ++i)
        {
            const float levelWeight = levelWeightOf (rms[(std::size_t) (s + i)], loud);
            steady[(std::size_t) i + 1] = steady[(std::size_t) i] + double (weight[(std::size_t) i] / levelWeight);
        }

        std::vector<long> bounds { 0 }; // segment starts, relative to s
        if (len >= 2 * minLen)
        {
            const double lambda = kSplitPenalty / hop;
            std::vector<double> best ((std::size_t) len + 1, 1.0e300);
            std::vector<long> from ((std::size_t) len + 1, 0);
            best[0] = 0.0;
            for (long j = minLen; j <= len; ++j)
            {
                const long iMin = std::max (0L, j - kMaxLookback);
                for (long i = iMin; i <= j - minLen; ++i)
                {
                    if (best[(std::size_t) i] > 1.0e299) continue;
                    const double c = best[(std::size_t) i] + st.cost (i, j) + lambda;
                    if (c < best[(std::size_t) j]) { best[(std::size_t) j] = c; from[(std::size_t) j] = i; }
                }
            }
            bounds.clear();
            for (long j = len; j > 0; j = from[(std::size_t) j]) bounds.push_back (from[(std::size_t) j]);
            std::reverse (bounds.begin(), bounds.end());
        }

        // join neighbours with (nearly) the same centre, closest pair first
        const auto segEnd = [&] (std::size_t k) { return k + 1 < bounds.size() ? bounds[k + 1] : len; };
        while (bounds.size() > 1)
        {
            std::size_t arg = 0;
            double bestDiff = 1.0e9;
            for (std::size_t k = 0; k + 1 < bounds.size(); ++k)
            {
                const double d = std::abs (st.mean (bounds[k], segEnd (k)) - st.mean (bounds[k + 1], segEnd (k + 1)));
                if (d < bestDiff) { bestDiff = d; arg = k; }
            }
            if (bestDiff >= kMergeCentres) break;
            bounds.erase (bounds.begin() + (long) arg + 1);
        }

        // a fragment that never settles (the scoop into a note, the glide between two) is not a note: it goes to
        // the note it leads into, or at the end of the region to the note it comes from
        const double minSteady = kMinStable / hop;
        for (std::size_t k = 0; bounds.size() > 1 && k < bounds.size();)
        {
            if (steady[(std::size_t) segEnd (k)] - steady[(std::size_t) bounds[k]] >= minSteady) { ++k; continue; }
            bounds.erase (bounds.begin() + (long) (k + 1 < bounds.size() ? k + 1 : k));
            k = 0;
        }

        // move each boundary to where the contour crosses the midpoint between the two centres
        for (std::size_t k = 1; k < bounds.size(); ++k)
        {
            const double cA = st.mean (bounds[k - 1], bounds[k]), cB = st.mean (bounds[k], segEnd (k));
            const float mid = float (0.5 * (cA + cB));
            const bool rising = cB > cA;
            const long reach = std::lround (0.15 / hop);
            const long lo = std::max (bounds[k - 1] + minLen, bounds[k] - reach), hi = std::min (segEnd (k) - minLen, bounds[k] + reach);
            long bestPos = -1;
            for (long j = std::max (1L, lo); j <= hi; ++j)
            {
                const bool crosses = rising ? (y[(std::size_t) j - 1] < mid && y[(std::size_t) j] >= mid)
                                            : (y[(std::size_t) j - 1] > mid && y[(std::size_t) j] <= mid);
                if (crosses && (bestPos < 0 || std::abs (j - bounds[k]) < std::abs (bestPos - bounds[k]))) bestPos = j;
            }
            if (bestPos >= 0) bounds[k] = bestPos;
        }

        for (std::size_t k = 0; k < bounds.size(); ++k)
        {
            Seg seg;
            seg.a = s + bounds[k];
            seg.b = s + segEnd (k);
            seg.centre = float (st.mean (bounds[k], segEnd (k)));
            out.push_back (seg);
        }
    }

}

// ---- robust pitch centre -----------------------------------------------------------------------

float pitchCentre (const PitchTrack& pt, long first, long last)
{
    first = std::max (0L, first);
    last = std::min (last, (long) pt.numFrames() - 1);
    std::vector<float> v, level;
    for (long i = first; i <= last; ++i)
        if (pt.midi[(std::size_t) i] > 0.0f)
        {
            v.push_back (pt.midi[(std::size_t) i]);
            level.push_back (pt.rms[(std::size_t) i]);
        }
    const long n = (long) v.size();
    if (n == 0) return 0.0f;
    if (n < 6)
    {
        std::nth_element (v.begin(), v.begin() + n / 2, v.end());
        return v[(std::size_t) n / 2];
    }

    // Vibrato is replaced by its centre line. Frames then count by how little the pitch moves there (scoops,
    // glides and releases count less) and by level (the loud part of a note is what is heard as its pitch).
    // The weighted mean of the middle half of the distribution ignores what is left of the outliers.
    const std::vector<float> z = removeVibrato (smooth3 (v), pt.hopSeconds);
    const float loud = percentile (level, 0.75);
    struct Item { float value, weight; };
    std::vector<Item> items ((std::size_t) n);
    double total = 0.0;
    for (long i = 0; i < n; ++i)
    {
        const long a = std::max (0L, i - 2), b = std::min (n - 1, i + 2);
        const float slope = (z[(std::size_t) b] - z[(std::size_t) a]) / float (double (b - a) * pt.hopSeconds);
        const float w = std::clamp (level[(std::size_t) i] / (loud + 1.0e-12f), 0.01f, 1.0f) / (1.0f + (slope / 5.0f) * (slope / 5.0f));
        items[(std::size_t) i] = { z[(std::size_t) i], w };
        total += w;
    }
    std::sort (items.begin(), items.end(), [] (const Item& x, const Item& y) { return x.value < y.value; });
    const double lo = 0.25 * total, hi = 0.75 * total;
    double acc = 0.0, sum = 0.0, wsum = 0.0;
    for (const auto& it : items)
    {
        const double a = acc, b = acc + it.weight;
        const double part = std::max (0.0, std::min (b, hi) - std::max (a, lo));
        sum += part * it.value;
        wsum += part;
        acc = b;
    }
    return wsum > 0.0 ? float (sum / wsum) : items[(std::size_t) n / 2].value;
}

// ---- segmentation ------------------------------------------------------------------------------

std::vector<Note> segmentMelodic (const PitchTrack& pt, double duration, bool detectSibilants)
{
    std::vector<Note> notes;
    const long n = (long) pt.numFrames();
    const double hop = pt.hopSeconds;
    if (n == 0 || hop <= 0.0) return notes;
    const auto fr = [hop] (double seconds) { return std::max (1L, std::lround (seconds / hop)); };

    // ---- silence threshold ----
    float silence = 1.0e-5f;
    {
        const float peak = *std::max_element (pt.rms.begin(), pt.rms.end());
        std::vector<float> loud;
        for (float r : pt.rms)
            if (r > 0.05f * peak) loud.push_back (r);
        const float ref = percentile (loud, 0.9);
        const float floorLevel = percentile (pt.rms, 0.1);
        silence = std::max (silence, std::clamp (3.0f * floorLevel, ref * 0.00316f, ref * 0.025f));
    }

    // ---- pitched regions, short unvoiced gaps bridged ----
    std::vector<float> p (pt.midi);
    std::vector<char> pitched ((std::size_t) n);
    for (long i = 0; i < n; ++i) pitched[(std::size_t) i] = p[(std::size_t) i] > 0.0f;
    {
        const long maxGap = fr (kBridgeGap);
        for (long i = 1; i < n;)
        {
            if (pitched[(std::size_t) i] || ! pitched[(std::size_t) i - 1]) { ++i; continue; }
            long j = i;
            while (j < n && ! pitched[(std::size_t) j]) ++j;
            if (j < n && j - i <= maxGap && std::abs (p[(std::size_t) j] - p[(std::size_t) i - 1]) < 4.0f)
                for (long k = i; k < j; ++k)
                {
                    const float a = float (k - i + 1) / float (j - i + 1);
                    p[(std::size_t) k] = p[(std::size_t) i - 1] * (1.0f - a) + p[(std::size_t) j] * a;
                    pitched[(std::size_t) k] = 1;
                }
            i = j;
        }
    }

    // level envelope in dB, lightly smoothed
    std::vector<float> env ((std::size_t) n);
    {
        std::vector<float> db ((std::size_t) n);
        for (long i = 0; i < n; ++i) db[(std::size_t) i] = 20.0f * std::log10 (std::max (pt.rms[(std::size_t) i], 1.0e-7f));
        for (long i = 0; i < n; ++i)
        {
            const long a = std::max (0L, i - 1), b = std::min (n - 1, i + 1);
            float s = 0.0f;
            for (long k = a; k <= b; ++k) s += db[(std::size_t) k];
            env[(std::size_t) i] = s / float (b - a + 1);
        }
    }

    // ---- pitched segments ----
    std::vector<Seg> segs;
    const long minNote = fr (kMinNote), dipWin = fr (kDipWindow);
    for (long a = 0; a < n;)
    {
        if (! pitched[(std::size_t) a]) { ++a; continue; }
        long b = a;
        while (b < n && pitched[(std::size_t) b]) ++b;
        if (b - a >= fr (kMinPitchedRegion))
        {
            // re-articulations: level dips with a clear rise on both sides
            struct Dip { long t; float depth; };
            std::vector<Dip> dips;
            for (long t = a + minNote; t < b - minNote; ++t)
            {
                if (! (env[(std::size_t) t] <= env[(std::size_t) t - 1] && env[(std::size_t) t] < env[(std::size_t) t + 1])) continue;
                float l = -1.0e9f, r = -1.0e9f;
                for (long k = std::max (a, t - dipWin); k < t; ++k) l = std::max (l, env[(std::size_t) k]);
                for (long k = t + 1; k <= std::min (b - 1, t + dipWin); ++k) r = std::max (r, env[(std::size_t) k]);
                const float depth = std::min (l, r) - env[(std::size_t) t];
                if (depth >= kDipDb) dips.push_back ({ t, depth });
            }
            std::sort (dips.begin(), dips.end(), [] (const Dip& x, const Dip& y) { return x.depth > y.depth; });
            std::vector<long> cuts;
            for (const auto& d : dips)
            {
                // one cut per valley: two cuts need a real level peak between them
                bool ok = true;
                for (long c : cuts)
                {
                    const long lo = std::min (c, d.t), hi = std::max (c, d.t);
                    float between = -1.0e9f;
                    for (long k = lo; k <= hi; ++k) between = std::max (between, env[(std::size_t) k]);
                    ok = ok && hi - lo >= minNote && between - std::max (env[(std::size_t) lo], env[(std::size_t) hi]) >= 0.5f * kDipDb;
                }
                if (ok) cuts.push_back (d.t);
            }
            std::sort (cuts.begin(), cuts.end());
            // cut where the valley floor begins, so a quiet voiced consonant starts the note it leads into
            for (std::size_t k = 0; k < cuts.size(); ++k)
            {
                const long limit = (k == 0 ? a : cuts[k - 1]) + minNote;
                const float floorLevel = env[(std::size_t) cuts[k]] + 2.0f;
                while (cuts[k] > limit && env[(std::size_t) cuts[k] - 1] <= floorLevel) --cuts[k];
            }
            cuts.insert (cuts.begin(), a);
            cuts.push_back (b);

            // A short piece far quieter than what surrounds it is a voiced consonant (m, n, l, a voiced stop), not
            // a note: it belongs to the note it leads into.
            const auto peakOf = [&] (std::size_t k)
            {
                float peak = -1.0e9f;
                for (long i = cuts[k]; i < cuts[k + 1]; ++i) peak = std::max (peak, env[(std::size_t) i]);
                return peak;
            };
            for (std::size_t k = 0; cuts.size() > 2 && k + 1 < cuts.size();)
            {
                const bool hasPrev = k > 0, hasNext = k + 2 < cuts.size();
                float around = 1.0e9f;
                if (hasPrev) around = std::min (around, peakOf (k - 1));
                if (hasNext) around = std::min (around, peakOf (k + 1));
                if (cuts[k + 1] - cuts[k] < fr (kMaxConsonant) && peakOf (k) < around - kConsonantDb)
                {
                    cuts.erase (cuts.begin() + (long) (hasNext ? k + 1 : k));
                    k = 0;
                }
                else
                    ++k;
            }
            for (std::size_t k = 0; k + 1 < cuts.size(); ++k)
                segmentByPitch (p, pt.rms, cuts[k], cuts[k + 1], hop, segs);
        }
        a = b;
    }

    // ---- slivers: merge into the contiguous neighbour that is closer in pitch ----
    for (;;)
    {
        long arg = -1;
        for (std::size_t k = 0; k < segs.size(); ++k)
            if (segs[k].b - segs[k].a < minNote && (arg < 0 || segs[k].b - segs[k].a < segs[(std::size_t) arg].b - segs[(std::size_t) arg].a))
                arg = (long) k;
        if (arg < 0) break;
        const auto k = (std::size_t) arg;
        const bool hasPrev = k > 0 && segs[k - 1].b == segs[k].a, hasNext = k + 1 < segs.size() && segs[k + 1].a == segs[k].b;
        const auto join = [&] (std::size_t first) // joins first and first + 1
        {
            auto& x = segs[first];
            const auto& y = segs[first + 1];
            const float wx = float (x.b - x.a), wy = float (y.b - y.a);
            x.centre = wx >= wy ? x.centre : y.centre; // the long one defines the pitch
            x.b = y.b;
            segs.erase (segs.begin() + (long) first + 1);
        };
        if (hasPrev && (! hasNext || std::abs (segs[k - 1].centre - segs[k].centre) <= std::abs (segs[k + 1].centre - segs[k].centre)))
            join (k - 1);
        else if (hasNext)
            join (k);
        else
            segs.erase (segs.begin() + arg); // isolated blip: treated as unpitched sound below
    }

    // ---- label frames: >= 0 segment index, -1 unpitched sound, -2 silence ----
    std::vector<long> label ((std::size_t) n);
    for (long i = 0; i < n; ++i) label[(std::size_t) i] = pt.rms[(std::size_t) i] >= silence ? -1 : -2;
    for (std::size_t k = 0; k < segs.size(); ++k)
        for (long i = segs[k].a; i < segs[k].b; ++i) label[(std::size_t) i] = (long) k;
    // tiny unpitched specks surrounded by silence are silence
    for (long i = 0; i < n;)
    {
        if (label[(std::size_t) i] != -1) { ++i; continue; }
        long j = i;
        while (j < n && label[(std::size_t) j] == -1) ++j;
        const bool silentBefore = i == 0 || label[(std::size_t) i - 1] == -2, silentAfter = j == n || label[(std::size_t) j] == -2;
        if (silentBefore && silentAfter && j - i < 3)
            for (long k = i; k < j; ++k) label[(std::size_t) k] = -2;
        i = j;
    }

    // ---- runs -> items ----
    enum class Kind { Pitched, Unpitched, Silence, Sibilant, Dropped };
    struct Item { Kind kind; long a, b; };
    std::vector<Item> items;
    for (long i = 0; i < n;)
    {
        long j = i;
        while (j < n && label[(std::size_t) j] == label[(std::size_t) i]) ++j;
        const long l = label[(std::size_t) i];
        items.push_back ({ l >= 0 ? Kind::Pitched : (l == -1 ? Kind::Unpitched : Kind::Silence), i, j });
        i = j;
    }

    // ---- unpitched sound: own note, or absorbed ----
    const long minSib = fr (kMinSibilant);
    for (std::size_t k = 0; k < items.size(); ++k)
    {
        auto& it = items[k];
        if (it.kind != Kind::Unpitched) continue;
        const bool nextPitched = k + 1 < items.size() && items[k + 1].kind == Kind::Pitched;
        const bool prevNote = k > 0 && (items[k - 1].kind == Kind::Pitched || items[k - 1].kind == Kind::Sibilant);
        const long len = it.b - it.a;

        float sib = 0.0f;
        for (long i = it.a; i < it.b; ++i) sib += pt.sibilance[(std::size_t) i];
        sib /= float (len);

        const bool isolated = ! nextPitched && ! prevNote;
        if (len >= minSib && ((detectSibilants && sib >= 0.15f) || isolated))
        {
            it.kind = Kind::Sibilant; // isolated noise is reported as Noise when sibilant detection is off
        }
        else if (nextPitched)
        {
            items[k + 1].a = it.a;
            it.kind = Kind::Dropped;
        }
        else if (prevNote)
        {
            items[k - 1].b = it.b;
            it.kind = Kind::Dropped;
        }
        else
        {
            it.kind = Kind::Silence;
        }
    }
    items.erase (std::remove_if (items.begin(), items.end(), [] (const Item& it) { return it.kind == Kind::Dropped; }), items.end());

    // ---- short silences inside a phrase belong to the note before them ----
    const long maxJoin = fr (kMaxJoinedSilence);
    for (std::size_t k = 1; k + 1 < items.size(); ++k)
        if (items[k].kind == Kind::Silence && items[k].b - items[k].a <= maxJoin
            && items[k - 1].kind != Kind::Silence && items[k + 1].kind != Kind::Silence)
        {
            items[k - 1].b = items[k].b;
            items[k].a = items[k].b;
        }

    // ---- notes ----
    for (const auto& it : items)
    {
        if (it.kind == Kind::Silence || it.b <= it.a) continue;
        Note note;
        note.kind = it.kind == Kind::Pitched ? NoteKind::Pitched : (detectSibilants ? NoteKind::Sibilant : NoteKind::Noise);
        note.srcStart = std::max (0.0, (double (it.a) - 0.5) * hop);
        note.srcEnd = it.b >= n ? duration : std::min (duration, (double (it.b) - 0.5) * hop);
        if (! notes.empty()) note.srcStart = std::max (note.srcStart, notes.back().srcEnd);
        if (note.srcEnd <= note.srcStart) continue;
        note.start = note.srcStart;
        note.end = note.srcEnd;
        notes.push_back (note);
    }
    return notes;
}
} // namespace vm::analysis
