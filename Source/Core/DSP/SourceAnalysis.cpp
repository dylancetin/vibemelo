// prepareSource: one-off analysis of a track's source audio for the renderer.
//
//  - Analysis marks. Where the PitchTrack (checked against the waveform) says the signal is voiced, marks are
//    pitch-synchronous and sit on the same waveform feature of every period. Elsewhere marks follow the
//    waveform's own short-time similarity if it has one, or a regular 5 ms grid if it is noise.
//    The PitchTrack is treated as a hint: its period is refined by autocorrelation, octave errors are
//    corrected, short gaps are bridged, and frames it calls voiced that are not periodic are demoted.
//  - A coarse RMS envelope (for attack shaping) and a transient map (for time stretching).
#include "SourceAnalysis.h"
#include "Renderer.h"
#include <algorithm>
#include <cmath>

namespace vm
{
namespace
{
    using i64 = std::int64_t;

    /** Centred moving average over len (made odd) samples; the signal is zero outside. */
    std::vector<float> boxcar (const std::vector<float>& in, int len)
    {
        len |= 1;
        if (len <= 1 || in.empty()) return in;
        const i64 n = (i64) in.size(), half = len / 2;
        std::vector<double> pre ((std::size_t) n + 1, 0.0);
        for (i64 i = 0; i < n; ++i) pre[(std::size_t) i + 1] = pre[(std::size_t) i] + in[(std::size_t) i];
        std::vector<float> out ((std::size_t) n);
        for (i64 i = 0; i < n; ++i)
        {
            const i64 a = std::max<i64> (0, i - half), b = std::min (n, i + half + 1);
            out[(std::size_t) i] = float ((pre[(std::size_t) b] - pre[(std::size_t) a]) / double (len));
        }
        return out;
    }

    /** Normalised cross-correlation on a (decimated) signal. */
    struct Correlator
    {
        std::vector<float> x;
        std::vector<double> sq; // prefix sums of x^2

        void finish()
        {
            sq.assign (x.size() + 1, 0.0);
            for (std::size_t i = 0; i < x.size(); ++i) sq[i + 1] = sq[i] + double (x[i]) * double (x[i]);
        }

        /** Best correlation over the lags l0..l1 for a window of w samples centred on c; lag is refined by a parabola. */
        double best (i64 c, int l0, int l1, int w, double& lag, std::vector<float>& scratch) const
        {
            lag = 0.0;
            if (l1 < l0 || w < 2) return 0.0;
            scratch.assign ((std::size_t) (l1 - l0 + 1), 0.0f);
            const i64 n = (i64) x.size();
            for (int l = l0; l <= l1; ++l)
            {
                const i64 n0 = c - (w + l) / 2;
                if (n0 < 0 || n0 + w + l > n) continue;
                const double xx = sq[(std::size_t) (n0 + w)] - sq[(std::size_t) n0];
                const double yy = sq[(std::size_t) (n0 + l + w)] - sq[(std::size_t) (n0 + l)];
                if (xx < w * 1.0e-10 || yy < w * 1.0e-10) continue;
                const float* a = x.data() + n0;
                const float* b = a + l;
                float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
                int i = 0;
                for (; i + 3 < w; i += 4)
                {
                    s0 += a[i] * b[i];
                    s1 += a[i + 1] * b[i + 1];
                    s2 += a[i + 2] * b[i + 2];
                    s3 += a[i + 3] * b[i + 3];
                }
                for (; i < w; ++i) s0 += a[i] * b[i];
                scratch[(std::size_t) (l - l0)] = float (double (s0 + s1 + s2 + s3) / std::sqrt (xx * yy));
            }
            const auto it = std::max_element (scratch.begin(), scratch.end());
            const auto bi = (std::size_t) (it - scratch.begin());
            lag = double (l0) + double (bi);
            if (bi > 0 && bi + 1 < scratch.size())
            {
                const double y0 = scratch[bi - 1], y1 = scratch[bi], y2 = scratch[bi + 1];
                const double den = y0 - 2.0 * y1 + y2;
                if (den < -1.0e-9) lag += std::clamp (0.5 * (y0 - y2) / den, -0.5, 0.5);
            }
            return *it;
        }
    };

    void buildEnvelopes (PreparedSource& p, const std::vector<float>& mono)
    {
        const i64 n = (i64) mono.size();
        p.envHop = std::max (1, (int) std::lround (p.sampleRate * 0.0015));
        const i64 hop = p.envHop;
        const i64 cells = n / hop + 1;

        // mean power of the signal and of its first difference (high-frequency emphasis) per cell, as prefix sums
        std::vector<double> preE ((std::size_t) cells + 1, 0.0), preH ((std::size_t) cells + 1, 0.0);
        for (i64 c = 0; c < cells; ++c)
        {
            double e = 0.0, h = 0.0;
            const i64 a = c * hop, b = std::min (n, a + hop);
            for (i64 i = a; i < b; ++i)
            {
                const double v = mono[(std::size_t) i];
                const double d = i > 0 ? v - double (mono[(std::size_t) i - 1]) : 0.0;
                e += v * v;
                h += d * d;
            }
            preE[(std::size_t) c + 1] = preE[(std::size_t) c] + e / double (hop);
            preH[(std::size_t) c + 1] = preH[(std::size_t) c] + h / double (hop);
        }
        const auto mean = [cells] (const std::vector<double>& pre, i64 a, i64 b) // cells [a, b)
        {
            a = std::clamp<i64> (a, 0, cells);
            b = std::clamp<i64> (b, 0, cells);
            return b > a ? (pre[(std::size_t) b] - pre[(std::size_t) a]) / double (b - a) : 0.0;
        };

        p.env.resize ((std::size_t) cells);
        for (i64 c = 0; c < cells; ++c) p.env[(std::size_t) c] = float (std::sqrt (mean (preE, c - 3, c + 4)));

        // Transients: the next 10 ms are much louder than the previous 20 ms, broadband or in the highs.
        const i64 ahead = std::max<i64> (1, std::llround (0.010 * p.sampleRate / double (hop)));
        const i64 behind = 2 * ahead;
        double maxE = 0.0, maxH = 0.0;
        for (i64 c = 0; c < cells; ++c)
        {
            maxE = std::max (maxE, mean (preE, c, c + ahead));
            maxH = std::max (maxH, mean (preH, c, c + ahead));
        }
        std::vector<float> protect ((std::size_t) cells, 0.0f);
        const i64 pre = std::max<i64> (1, std::llround (0.004 * p.sampleRate / double (hop)));
        const i64 post = std::max<i64> (1, std::llround (0.016 * p.sampleRate / double (hop)));
        for (i64 c = 0; c < cells; ++c)
        {
            const double aE = mean (preE, c, c + ahead), bE = mean (preE, c - behind, c);
            const double aH = mean (preH, c, c + ahead), bH = mean (preH, c - behind, c);
            const bool onset = (aE > 1.0e-4 * maxE && aE > 3.0 * bE + 1.0e-5 * maxE)
                            || (aH > 1.0e-3 * maxH && aH > 4.0 * bH + 1.0e-4 * maxH);
            if (! onset) continue;
            for (i64 k = std::max<i64> (0, c - pre); k <= std::min (cells - 1, c + post); ++k) protect[(std::size_t) k] = 1.0f;
        }
        const auto soft = boxcar (protect, 5);
        p.stretch.resize ((std::size_t) cells);
        p.stretchCum.assign ((std::size_t) cells + 1, 0.0);
        for (i64 c = 0; c < cells; ++c)
        {
            p.stretch[(std::size_t) c] = std::clamp (1.0f - soft[(std::size_t) c], 0.0f, 1.0f);
            p.stretchCum[(std::size_t) c + 1] = p.stretchCum[(std::size_t) c] + double (p.stretch[(std::size_t) c]) * double (hop);
        }
    }

    struct FramePitch
    {
        double period = 0.0; // source samples; 0 = unvoiced
        double alt[3] = { 0.0, 0.0, 0.0 }; // refined candidates: half, as tracked, double
        float val[3] = { 0.0f, 0.0f, 0.0f };
        float threshold = 1.0f;
        bool voiced = false;
    };

    void buildMarks (PreparedSource& p, const std::vector<float>& mono)
    {
        const double fs = p.sampleRate;
        const i64 n = (i64) mono.size();
        const i64 hop = std::max<i64> (1, std::llround (0.005 * fs));
        const i64 unvoicedSpacing = hop;
        const i64 numFrames = n / hop + 1;

        // ---- decimated mono signal for correlation ----
        const int dec = std::max (1, (int) std::lround (fs / 11025.0));
        const double fd = fs / double (dec);
        Correlator corr;
        {
            const auto lp = dec > 1 ? boxcar (boxcar (mono, dec), dec) : mono;
            corr.x.resize ((std::size_t) (n / dec + 1), 0.0f);
            for (i64 i = 0; i * dec < n; ++i) corr.x[(std::size_t) i] = lp[(std::size_t) (i * dec)];
            corr.finish();
        }
        std::vector<float> scratch;
        const int minLag = std::max (4, (int) std::lround (fd / 1200.0));
        const int maxLag = (int) std::lround (fd / 45.0);

        // ---- period candidates from the pitch track, refined and checked per 5 ms frame ----
        std::vector<FramePitch> frames ((std::size_t) numFrames);
        const PitchTrack* pt = p.pitch.get();
        if (pt != nullptr && pt->hopSeconds > 0.0 && ! pt->midi.empty())
        {
            const i64 tn = (i64) pt->midi.size();
            const double hs = pt->hopSeconds;
            std::vector<i64> prevValid ((std::size_t) tn), nextValid ((std::size_t) tn);
            for (i64 i = 0, last = -1; i < tn; ++i)
            {
                if (pt->midi[(std::size_t) i] > 0.0f) last = i;
                prevValid[(std::size_t) i] = last;
            }
            for (i64 i = tn - 1, next = -1; i >= 0; --i)
            {
                if (pt->midi[(std::size_t) i] > 0.0f) next = i;
                nextValid[(std::size_t) i] = next;
            }
            const auto midiAt = [&] (double t, bool& direct) -> double
            {
                const double x = std::clamp (t / hs, 0.0, double (tn - 1));
                const i64 i0 = (i64) x, i1 = std::min (tn - 1, i0 + 1);
                const double m0 = pt->midi[(std::size_t) i0], m1 = pt->midi[(std::size_t) i1];
                direct = true;
                if (m0 > 0.0 && m1 > 0.0) return std::abs (m1 - m0) < 6.0 ? m0 + (x - double (i0)) * (m1 - m0) : (x - double (i0) < 0.5 ? m0 : m1);
                if (m0 > 0.0) return m0;
                if (m1 > 0.0) return m1;
                direct = false;
                const i64 a = prevValid[(std::size_t) i0], b = nextValid[(std::size_t) i1];
                if (a >= 0 && b >= 0 && double (b - a) * hs <= 0.12)
                    return pt->midi[(std::size_t) a] + (x - double (a)) / double (b - a) * (pt->midi[(std::size_t) b] - pt->midi[(std::size_t) a]);
                if (a >= 0 && (x - double (a)) * hs <= 0.04) return pt->midi[(std::size_t) a];
                if (b >= 0 && (double (b) - x) * hs <= 0.04) return pt->midi[(std::size_t) b];
                return 0.0;
            };

            for (i64 f = 0; f < numFrames; ++f)
            {
                auto& fr = frames[(std::size_t) f];
                bool direct = false;
                const double t = double (f * hop) / fs;
                const double midi = midiAt (t, direct);
                if (midi <= 0.0) continue;
                const double hz = std::clamp (midiToHz (midi), 45.0, 1200.0);
                const double pd = fd / hz; // period in decimated samples
                const i64 c = f * hop / dec;
                const int w = (int) std::clamp (std::lround (2.5 * pd), std::lround (0.010 * fd), std::lround (0.045 * fd));

                const auto probe = [&] (int slot, double centre, double width)
                {
                    const int l0 = std::max (minLag, (int) std::floor (centre * (1.0 - width)));
                    const int l1 = std::min (maxLag, (int) std::ceil (centre * (1.0 + width)));
                    if (centre < double (minLag) || centre > double (maxLag) || l1 < l0) return;
                    double lag = 0.0;
                    fr.val[slot] = float (corr.best (c, l0, l1, w, lag, scratch));
                    fr.alt[slot] = lag * double (dec);
                };
                probe (0, 0.5 * pd, 0.10);
                probe (1, pd, 0.15);
                probe (2, 2.0 * pd, 0.10);

                // smallest period that explains the signal about as well as the best one
                const float top = std::max ({ fr.val[0], fr.val[1], fr.val[2] });
                int pick = 1;
                if (fr.val[0] >= 0.9f * top && fr.val[0] > 0.5f) pick = 0;
                else if (fr.val[1] >= 0.85f * top) pick = 1;
                else if (fr.val[2] >= 0.85f * top) pick = 2;

                float conf = 1.0f;
                if (! pt->voiced.empty())
                    conf = pt->voiced[(std::size_t) std::clamp<i64> (std::llround (t / hs), 0, (i64) pt->voiced.size() - 1)];
                fr.threshold = direct && conf >= 0.5f ? 0.3f : 0.5f;
                if (fr.val[pick] >= fr.threshold && fr.alt[pick] > 0.0)
                {
                    fr.voiced = true;
                    fr.period = fr.alt[pick];
                }
            }

            // continuity: a frame whose period is about an octave away from its neighbourhood takes the
            // alternative that agrees with it, if there is one
            std::vector<double> fixedPeriod ((std::size_t) numFrames, 0.0), nearScratch;
            for (i64 f = 0; f < numFrames; ++f)
            {
                const auto& fr = frames[(std::size_t) f];
                fixedPeriod[(std::size_t) f] = fr.period;
                if (! fr.voiced) continue;
                std::vector<double>& near = nearScratch;
                near.clear();
                for (i64 k = f - 4; k <= f + 4; ++k)
                    if (k != f && k >= 0 && k < numFrames && frames[(std::size_t) k].voiced)
                        near.push_back (frames[(std::size_t) k].period);
                if (near.size() < 3) continue;
                std::nth_element (near.begin(), near.begin() + (std::ptrdiff_t) (near.size() / 2), near.end());
                const double med = near[near.size() / 2];
                const double ratio = fr.period / med;
                if (ratio > 0.7 && ratio < 1.4) continue;
                for (int s = 0; s < 3; ++s)
                    if (fr.alt[s] > 0.0 && fr.alt[s] / med > 0.8 && fr.alt[s] / med < 1.25 && fr.val[s] >= 0.8f * fr.threshold)
                        fixedPeriod[(std::size_t) f] = fr.alt[s];
            }
            for (i64 f = 0; f < numFrames; ++f) frames[(std::size_t) f].period = fixedPeriod[(std::size_t) f];

            // close one-frame holes, drop voiced runs shorter than 20 ms
            for (i64 f = 1; f + 1 < numFrames; ++f)
            {
                auto& fr = frames[(std::size_t) f];
                const auto& a = frames[(std::size_t) f - 1];
                const auto& b = frames[(std::size_t) f + 1];
                if (! fr.voiced && a.voiced && b.voiced && fr.val[1] > 0.0f)
                {
                    fr.voiced = true;
                    fr.period = 0.5 * (a.period + b.period);
                }
            }
            for (i64 f = 0; f < numFrames;)
            {
                if (! frames[(std::size_t) f].voiced) { ++f; continue; }
                i64 e = f;
                while (e < numFrames && frames[(std::size_t) e].voiced) ++e;
                if (e - f < 4)
                    for (i64 k = f; k < e; ++k) frames[(std::size_t) k].voiced = false;
                f = e;
            }
        }

        // ---- pitch-synchronous marks inside voiced runs, on the peaks of a low-passed waveform ----
        std::vector<double> voicedMarks;
        std::vector<i64> voicedRun; // first frame of the run each mark belongs to
        {
            const int lpLen = std::max (1, (int) std::lround (fs / 1500.0));
            const auto lp = boxcar (boxcar (mono, lpLen), lpLen);
            std::vector<i64> run;
            for (i64 fa = 0; fa < numFrames;)
            {
                if (! frames[(std::size_t) fa].voiced) { ++fa; continue; }
                i64 fb = fa;
                while (fb + 1 < numFrames && frames[(std::size_t) fb + 1].voiced) ++fb;

                const i64 spanA = std::max<i64> (0, fa * hop - hop / 2), spanB = std::min (n, fb * hop + hop / 2 + 1);
                const auto periodAt = [&] (i64 pos)
                {
                    const double x = std::clamp (double (pos) / double (hop), double (fa), double (fb));
                    const i64 f0 = (i64) x, f1 = std::min (fb, f0 + 1);
                    const double a = x - double (f0);
                    return frames[(std::size_t) f0].period * (1.0 - a) + frames[(std::size_t) f1].period * a;
                };

                // polarity and starting point: the strongest peak of the run
                float bestPos = 0.0f, bestNeg = 0.0f;
                i64 atPos = spanA, atNeg = spanA;
                for (i64 i = spanA; i < spanB; ++i)
                {
                    const float v = lp[(std::size_t) i];
                    if (v > bestPos) { bestPos = v; atPos = i; }
                    if (-v > bestNeg) { bestNeg = -v; atNeg = i; }
                }
                const float pol = bestPos >= bestNeg ? 1.0f : -1.0f;
                const i64 start = pol > 0.0f ? atPos : atNeg;

                const auto track = [&] (i64 from, int dir, std::vector<i64>& out)
                {
                    i64 pos = from;
                    for (;;)
                    {
                        const double period = periodAt (pos);
                        const i64 pred = pos + dir * (i64) std::llround (period);
                        const i64 w = std::max<i64> (1, (i64) std::llround (0.15 * period));
                        i64 best = pred;
                        float bestScore = 0.0f;
                        for (i64 m = std::max<i64> (0, pred - w); m <= std::min (n - 1, pred + w); ++m)
                        {
                            const float score = pol * lp[(std::size_t) m] * (1.0f - 0.4f * float (std::abs (m - pred)) / float (w));
                            if (score > bestScore) { bestScore = score; best = m; }
                        }
                        // climb to the actual peak (the weighting above only chooses which one)
                        while (best + 1 < n && pol * lp[(std::size_t) best + 1] > pol * lp[(std::size_t) best] && best < pred + w) ++best;
                        while (best > 0 && pol * lp[(std::size_t) best - 1] > pol * lp[(std::size_t) best] && best > pred - w) --best;
                        if (best < spanA || best >= spanB || dir * (best - pos) < 8) break;
                        out.push_back (best);
                        pos = best;
                    }
                };
                run.clear();
                track (start, -1, run);
                std::reverse (run.begin(), run.end());
                run.push_back (start);
                track (start, +1, run);

                for (const i64 m : run)
                {
                    // keep a sane distance to the previous run's last mark
                    if (! voicedMarks.empty() && double (m) - voicedMarks.back() < std::max (8.0, 0.6 * periodAt (m))) continue;
                    // sub-sample position of the peak, so that the mark spacing is the true period
                    double fine = double (m);
                    if (m > 0 && m + 1 < n)
                    {
                        const double y0 = pol * lp[(std::size_t) m - 1], y1 = pol * lp[(std::size_t) m], y2 = pol * lp[(std::size_t) m + 1];
                        const double den = y0 - 2.0 * y1 + y2;
                        if (y1 >= y0 && y1 >= y2 && den < -1.0e-12) fine += std::clamp (0.5 * (y0 - y2) / den, -0.5, 0.5);
                    }
                    voicedMarks.push_back (fine);
                    voicedRun.push_back (fa);
                }
                fa = fb + 1;
            }
        }

        // ---- fill everything else: waveform-similar spacing where there is one, a regular grid otherwise ----
        const int simLo = std::max (minLag, (int) std::lround (0.0035 * fd));
        const int simHi = (int) std::lround (0.0105 * fd);
        const int simWin = (int) std::lround (0.010 * fd);
        const auto similarLag = [&] (i64 pos) -> i64 // 0 if the signal is not self-similar here
        {
            double lag = 0.0;
            if (corr.best (pos / dec, simLo, simHi, simWin, lag, scratch) < 0.55) return 0;
            // prefer the shortest lag that is nearly as good (scratch holds the values)
            const float top = *std::max_element (scratch.begin(), scratch.end());
            for (std::size_t i = 1; i + 1 < scratch.size(); ++i)
                if (scratch[i] >= 0.92f * top && scratch[i] >= scratch[i - 1] && scratch[i] >= scratch[i + 1])
                    return (i64) std::llround (double (simLo + (int) i) * double (dec));
            return (i64) std::llround (lag * double (dec));
        };

        p.marks.clear();
        p.markKind.clear();
        const auto fill = [&] (double fromPos, double toPos) // adds marks strictly inside (from, to)
        {
            i64 pos = (i64) std::llround (fromPos);
            const i64 to = (i64) std::floor (toPos);
            for (;;)
            {
                const i64 sim = pos >= 0 && pos < n ? similarLag (pos) : 0;
                const i64 step = sim > 0 ? sim : unvoicedSpacing;
                if (pos + step + step / 2 >= to) break;
                pos += step;
                p.marks.push_back (double (pos));
                p.markKind.push_back (sim > 0 ? MarkKind::Periodic : MarkKind::Noise);
            }
        };

        const i64 lead = -4 * unvoicedSpacing, tail = n + 4 * unvoicedSpacing;
        p.marks.push_back (double (lead));
        p.markKind.push_back (MarkKind::Noise);
        double last = double (lead);
        for (std::size_t k = 0; k < voicedMarks.size(); ++k)
        {
            const double m = voicedMarks[k];
            if (k == 0 || voicedRun[k] != voicedRun[k - 1]) fill (last, m); // never inside a voiced run
            p.marks.push_back (m);
            p.markKind.push_back (MarkKind::Voiced);
            last = m;
        }
        fill (last, double (tail));
        p.marks.push_back (double (tail));
        p.markKind.push_back (MarkKind::Noise);

        p.maxInterval = 1.0;
        for (std::size_t i = 1; i < p.marks.size(); ++i) p.maxInterval = std::max (p.maxInterval, p.marks[i] - p.marks[i - 1]);
    }
} // namespace

std::size_t PreparedSource::intervalAt (double s) const
{
    const auto it = std::upper_bound (marks.begin(), marks.end(), s);
    const auto idx = (std::size_t) (it - marks.begin());
    return std::clamp<std::size_t> (idx, 1, marks.size() - 1) - 1;
}

double PreparedSource::stretchIntegral (double s) const
{
    if (s <= 0.0 || stretch.empty()) return s;
    const auto cells = (i64) stretch.size();
    const i64 cell = (i64) (s / double (envHop));
    if (cell >= cells) return stretchCum[(std::size_t) cells] + (s - double (cells * envHop));
    return stretchCum[(std::size_t) cell] + double (stretch[(std::size_t) cell]) * (s - double (cell * envHop));
}

double PreparedSource::powerIntegral (double s) const
{
    if (s <= 0.0 || powerCum.size() < 2) return 0.0;
    const double x = s / double (envHop);
    const auto cells = powerCum.size() - 1;
    if (x >= double (cells)) return powerCum[cells];
    const auto c = (std::size_t) x;
    return powerCum[c] + (x - double (c)) * (powerCum[c + 1] - powerCum[c]);
}

float PreparedSource::envAt (double s) const
{
    if (env.empty()) return 0.0f;
    const double x = std::clamp (s / double (envHop) - 0.5, 0.0, double (env.size() - 1));
    const auto i0 = (std::size_t) x, i1 = std::min (i0 + 1, env.size() - 1);
    const auto a = float (x - double (i0));
    return env[i0] * (1.0f - a) + env[i1] * a;
}

std::shared_ptr<const PreparedSource> prepareSource (std::shared_ptr<const AudioData> audio, std::shared_ptr<const PitchTrack> pitch)
{
    auto p = std::make_shared<PreparedSource>();
    if (audio == nullptr) audio = std::make_shared<AudioData>();
    p->audio = audio;
    p->pitch = std::move (pitch);
    p->sampleRate = audio->sampleRate > 0.0 ? audio->sampleRate : 44100.0;

    std::size_t n = audio->numFrames();
    for (const auto& ch : audio->channels) n = std::min (n, ch.size());
    p->numFrames = (i64) n;

    std::vector<float> mono (n, 0.0f);
    if (audio->numChannels() == 1)
        std::copy_n (audio->channels[0].begin(), n, mono.begin());
    else if (audio->numChannels() > 1)
    {
        const float scale = 1.0f / float (audio->numChannels());
        for (const auto& ch : audio->channels)
            for (std::size_t i = 0; i < n; ++i) mono[i] += ch[i] * scale;
    }

    buildEnvelopes (*p, mono);
    {
        const std::size_t hop = (std::size_t) p->envHop, cells = p->env.size();
        const double scale = audio->numChannels() > 0 ? 1.0 / double (audio->numChannels()) : 0.0;
        p->powerCum.assign (cells + 1, 0.0);
        for (std::size_t c = 0; c < cells; ++c)
        {
            double e = 0.0;
            for (const auto& ch : audio->channels)
                for (std::size_t i = c * hop; i < std::min (n, (c + 1) * hop); ++i) e += double (ch[i]) * double (ch[i]);
            p->powerCum[c + 1] = p->powerCum[c] + e * scale;
        }
    }
    buildMarks (*p, mono);
    return p;
}
} // namespace vm
