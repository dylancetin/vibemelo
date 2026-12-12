// Monophonic pitch tracker.
//
//   1. The mono signal is high-passed (rumble), low-passed at ~3 kHz and decimated to roughly 11-16 kHz.
//   2. Per frame, a window-normalised difference function (YIN's cumulative mean normalisation, computed from
//      an FFT autocorrelation on a centred window) yields a handful of period candidates.
//   3. A Viterbi pass over {candidates, unvoiced} picks the path: it penalises pitch jumps and voicing changes,
//      which removes octave flicker and voiced/unvoiced chatter inside held notes.
//   4. The chosen period of every voiced frame is refined at the full sample rate on a short, centred window
//      adapted to the period (accurate to about a cent on clean signals, follows vibrato without smearing).
#include "AnalysisInternal.h"
#include "Fft.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vm::analysis
{
namespace
{
    constexpr double kPi = 3.14159265358979323846;
    constexpr int kMaxCand = 6;

    struct FrameCands
    {
        int count = 0;
        float lag[kMaxCand] {};   // period in decimated samples (fractional)
        float v[kMaxCand] {};     // normalised difference at the dip: 0 = perfectly periodic, ~1 = noise
        float st[kMaxCand] {};    // pitch in semitones (arbitrary reference)
        float level = 0.0f;       // rms of the band-limited frame
    };

    // Viterbi tuning. Costs are in units of "A * normalised difference".
    constexpr float kObsScale = 8.0f;      // A
    constexpr float kVoicingThreshold = 0.42f; // a frame is as likely voiced as unvoiced at this difference value
    constexpr float kOctaveBias = 0.05f;   // per octave: prefer the shorter period among near-equal dips
    constexpr float kSwitchCost = 2.2f;    // voiced <-> unvoiced
    constexpr float kJumpPerSemitone = 2.0f;
    constexpr float kJumpFree = 0.45f;     // semitones per frame that cost nothing (vibrato, glides)
    constexpr float kJumpMax = 5.0f;
    constexpr float kRangePenalty = 0.15f; // per octave beyond one octave from the voice's median pitch

    std::vector<float> designLowpass (double cutoffHz, double transitionHz, double sampleRate)
    {
        int taps = (int) std::ceil (3.3 * sampleRate / transitionHz);
        taps = std::clamp (taps | 1, 9, 511);
        std::vector<float> h ((std::size_t) taps);
        const int half = taps / 2;
        const double fc = cutoffHz / sampleRate;
        double sum = 0.0;
        for (int k = 0; k < taps; ++k)
        {
            const int m = k - half;
            const double sinc = m == 0 ? 2.0 * fc : std::sin (2.0 * kPi * fc * m) / (kPi * m);
            const double w = 0.54 - 0.46 * std::cos (2.0 * kPi * k / (taps - 1));
            h[(std::size_t) k] = float (sinc * w);
            sum += sinc * w;
        }
        for (auto& c : h) c = float (c / sum);
        return h;
    }
}

std::vector<float> mixToMono (const AudioData& audio)
{
    const std::size_t n = audio.numFrames();
    std::vector<float> mono (n, 0.0f);
    if (audio.channels.empty()) return mono;
    if (audio.channels.size() == 1) return audio.channels.front();
    const float g = 1.0f / float (audio.channels.size());
    for (const auto& ch : audio.channels)
    {
        const std::size_t m = std::min (n, ch.size());
        for (std::size_t i = 0; i < m; ++i) mono[i] += ch[i] * g;
    }
    return mono;
}

int hopSamples (double sampleRate)
{
    return std::max (1, (int) std::lround (sampleRate * 256.0 / 44100.0));
}

std::size_t frameCount (std::size_t numSamples, int hop)
{
    return numSamples == 0 ? 0 : numSamples / (std::size_t) hop + 1;
}

std::vector<float> frameMeanSquare (const std::vector<float>& x, int hop, std::size_t frames, int window)
{
    std::vector<float> out (frames, 0.0f);
    std::vector<float> w ((std::size_t) window);
    double wsum = 0.0;
    for (int k = 0; k < window; ++k)
    {
        w[(std::size_t) k] = float (0.5 - 0.5 * std::cos (2.0 * kPi * (k + 0.5) / window));
        wsum += w[(std::size_t) k];
    }
    const long n = (long) x.size();
    for (std::size_t i = 0; i < frames; ++i)
    {
        const long start = (long) i * hop - window / 2;
        const long k0 = std::max (0L, -start), k1 = std::min ((long) window, n - start);
        double acc = 0.0;
        for (long k = k0; k < k1; ++k)
        {
            const float s = x[(std::size_t) (start + k)];
            acc += double (w[(std::size_t) k] * s * s);
        }
        out[i] = float (acc / wsum);
    }
    return out;
}

void initPitchTrack (PitchTrack& pt, const std::vector<float>& mono, double sampleRate)
{
    const int hop = hopSamples (sampleRate);
    const std::size_t frames = frameCount (mono.size(), hop);
    pt.hopSeconds = double (hop) / sampleRate;
    pt.midi.assign (frames, 0.0f);
    pt.voiced.assign (frames, 0.0f);
    pt.sibilance.assign (frames, 0.0f);
    pt.rms = frameMeanSquare (mono, hop, frames, 4 * hop);
    for (auto& v : pt.rms) v = std::sqrt (v);
}

bool trackPitch (const std::vector<float>& mono, double sr, const AnalysisOptions& opt, PitchTrack& pt, const Progress& progress)
{
    const long n = (long) mono.size();
    const int hop = hopSamples (sr);
    const std::size_t frames = pt.numFrames();
    if (frames == 0 || n == 0) return true;

    const double minHz = std::clamp ((double) opt.minHz, 20.0, sr / 8.0);
    const double maxHz = std::clamp ((double) opt.maxHz, minHz * 1.5, sr / 4.0);

    // ---- 1. band limiting -------------------------------------------------------------------------
    const double cutoff = std::min (3000.0, 0.375 * sr);
    const auto fir = designLowpass (cutoff, std::min (2000.0, cutoff * 0.66), sr);
    const long half = (long) fir.size() / 2;

    // full-rate refinement needs to read up to maxLag + window around any frame centre
    const long maxLagFull = (long) std::ceil (sr / minHz) + 4;
    const long maxWinFull = (long) std::ceil (0.032 * sr);
    const long margin = maxLagFull + maxWinFull + 8;

    std::vector<float> hp ((std::size_t) (n + 2 * half), 0.0f); // zero padded by `half` on both sides
    {
        // two cascaded one-pole high-passes
        const double a = 1.0 / (1.0 + 2.0 * kPi * std::min (25.0, minHz * 0.4) / sr);
        double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
        for (long i = 0; i < n; ++i)
        {
            const double x = mono[(std::size_t) i];
            y1 = a * (y1 + x - x1); x1 = x;
            y2 = a * (y2 + y1 - x2); x2 = y1;
            hp[(std::size_t) (i + half)] = float (y2);
        }
    }
    if (! progress (0.02f)) return false;

    std::vector<float> lp ((std::size_t) (n + 2 * margin), 0.0f); // zero padded by `margin`
    std::vector<float> hf ((std::size_t) n);
    {
        const std::size_t taps = fir.size();
        const float* h = fir.data();
        for (long i = 0; i < n; ++i)
        {
            const float* x = hp.data() + i;
            float acc = 0.0f;
            for (std::size_t k = 0; k < taps; ++k) acc += h[k] * x[k];
            lp[(std::size_t) (i + margin)] = acc;
            hf[(std::size_t) i] = x[half] - acc;
            if ((i & 0xffff) == 0 && ! progress (0.02f + 0.13f * float (i) / float (n))) return false;
        }
    }

    // ---- sibilance: share of energy above the cutoff ----------------------------------------------
    {
        std::vector<float> band ((std::size_t) n);
        for (long i = 0; i < n; ++i) band[(std::size_t) i] = hp[(std::size_t) (i + half)];
        const auto eAll = frameMeanSquare (band, hop, frames, 4 * hop);
        const auto eHigh = frameMeanSquare (hf, hop, frames, 4 * hop);
        for (std::size_t i = 0; i < frames; ++i)
        {
            const float ratio = eHigh[i] / (eAll[i] + 1.0e-12f);
            const float s = std::clamp ((ratio - 0.2f) / 0.5f, 0.0f, 1.0f);
            const float gate = std::clamp (std::sqrt (eAll[i]) / 3.0e-4f, 0.0f, 1.0f);
            pt.sibilance[i] = s * s * (3.0f - 2.0f * s) * gate; // scaled down for voiced frames below
        }
    }
    hp.clear(); hp.shrink_to_fit();
    hf.clear(); hf.shrink_to_fit();
    if (! progress (0.17f)) return false;

    // ---- 2. candidates on the decimated signal ----------------------------------------------------
    const int factor = std::max (1, (int) std::floor (sr / 11000.0));
    const double fsd = sr / factor;
    const long nd = (n + factor - 1) / factor;
    std::vector<float> xd ((std::size_t) nd);
    for (long j = 0; j < nd; ++j) xd[(std::size_t) j] = lp[(std::size_t) (j * factor + margin)];

    const long tauMax = (long) std::ceil (fsd / minHz) + 2;
    const long tauLo = std::max (2L, (long) std::floor (fsd / maxHz));
    const long tauHi = tauMax - 1;
    const long win = (long) std::lround (0.025 * fsd);
    const long L = win + tauMax;
    const Fft fft (Fft::nextPow2 ((std::size_t) (L + tauMax + 1)));
    const std::size_t N = fft.size();
    std::vector<double> re (N), im (N), ps ((std::size_t) L + 1), cm ((std::size_t) tauMax + 2);

    std::vector<FrameCands> cands (frames);
    const double stRef = 12.0 * std::log2 (fsd);

    for (std::size_t i = 0; i < frames; ++i)
    {
        if ((i & 63) == 0 && ! progress (0.17f + 0.63f * float (i) / float (frames))) return false;

        const long centre = (long) std::lround (double (i) * hop / factor);
        const long start = centre - L / 2;
        std::fill (re.begin(), re.end(), 0.0);
        std::fill (im.begin(), im.end(), 0.0);
        ps[0] = 0.0;
        for (long k = 0; k < L; ++k)
        {
            const long idx = start + k;
            const double s = idx >= 0 && idx < nd ? double (xd[(std::size_t) idx]) : 0.0;
            re[(std::size_t) k] = s;
            ps[(std::size_t) k + 1] = ps[(std::size_t) k] + s * s;
        }
        auto& fc = cands[i];
        fc.level = float (std::sqrt (ps[(std::size_t) L] / double (L)));
        if (ps[(std::size_t) L] <= 1.0e-14 * double (L)) continue;

        fft.forward (re.data(), im.data());
        for (std::size_t k = 0; k < N; ++k)
        {
            re[k] = re[k] * re[k] + im[k] * im[k];
            im[k] = 0.0;
        }
        fft.forward (re.data(), im.data()); // power spectrum is real and even: forward == inverse * N
        const double scale = 1.0 / double (N);

        // window-normalised difference function with cumulative mean normalisation
        double running = 0.0;
        cm[0] = 1.0;
        for (long tau = 1; tau <= tauMax; ++tau)
        {
            const double m = ps[(std::size_t) (L - tau)] + ps[(std::size_t) L] - ps[(std::size_t) tau];
            const double d = std::max (0.0, m - 2.0 * re[(std::size_t) tau] * scale) / double (L - tau);
            running += d;
            cm[(std::size_t) tau] = running > 0.0 ? d * double (tau) / running : 1.0;
        }

        // dips
        struct Dip { float lag, v; };
        Dip dips[64];
        int numDips = 0;
        for (long tau = tauLo; tau <= tauHi && numDips < 64; ++tau)
        {
            const double a = cm[(std::size_t) tau - 1], b = cm[(std::size_t) tau], c = cm[(std::size_t) tau + 1];
            if (! (b < a && b <= c) || b > 0.9) continue;
            const double denom = a - 2.0 * b + c;
            const double off = denom > 1.0e-12 ? std::clamp (0.5 * (a - c) / denom, -0.5, 0.5) : 0.0;
            dips[numDips++] = { float (double (tau) + off), float (std::max (0.0, b - 0.25 * (a - c) * off)) };
        }
        if (numDips > kMaxCand)
        {
            // keep the best ones; among equally deep dips the shorter periods (a tone's subharmonics are all deep)
            const auto rank = [] (const Dip& d) { return d.v + kOctaveBias * std::log2 (d.lag); };
            std::partial_sort (dips, dips + kMaxCand, dips + numDips, [&rank] (const Dip& x, const Dip& y) { return rank (x) < rank (y); });
            numDips = kMaxCand;
        }
        std::sort (dips, dips + numDips, [] (const Dip& x, const Dip& y) { return x.lag < y.lag; });
        fc.count = numDips;
        for (int k = 0; k < numDips; ++k)
        {
            fc.lag[k] = dips[k].lag;
            fc.v[k] = dips[k].v;
            fc.st[k] = float (stRef - 12.0 * std::log2 ((double) dips[k].lag));
        }
    }

    // level gate: frames far below the programme level cannot be voiced
    {
        std::vector<float> levels;
        levels.reserve (frames);
        for (const auto& c : cands) levels.push_back (c.level);
        std::sort (levels.begin(), levels.end());
        const float ref = levels[(std::size_t) (double (levels.size() - 1) * 0.95)];
        const float gate = std::max (3.0e-5f, ref * 0.003f); // -50 dB re. loud frames
        for (auto& c : cands)
            if (c.level < gate) c.count = 0;

        // The analysis window reaches beyond the frame: at an abrupt onset or cut-off the frames just outside the
        // sound would still "hear" its pitch (and estimate it badly). Leave those to the level.
        for (long i = 0; i < (long) frames; ++i)
        {
            float around = 0.0f;
            for (long k = std::max (0L, i - 3); k <= std::min ((long) frames - 1, i + 3); ++k) around = std::max (around, pt.rms[(std::size_t) k]);
            if (pt.rms[(std::size_t) i] < 0.1f * around) cands[(std::size_t) i].count = 0;
        }
    }

    // ---- 3. Viterbi -------------------------------------------------------------------------------
    constexpr int kStates = kMaxCand + 1, kUnvoiced = kMaxCand;
    constexpr float kInf = 1.0e30f;
    std::vector<std::uint8_t> back (frames * (std::size_t) kStates);
    std::vector<int> state (frames, kUnvoiced);

    // rangeCentre > 0: pitches more than an octave away from it get increasingly unlikely
    const auto viterbi = [&] (float rangeCentre)
    {
        float cost[kStates], next[kStates];
        for (auto& c : cost) c = kInf;
        cost[kUnvoiced] = 0.0f;
        int prevCount = 0;
        const FrameCands* prev = nullptr;

        for (std::size_t i = 0; i < frames; ++i)
        {
            const auto& fc = cands[i];
            float lagBest = 1.0f, vBest = 2.0f;
            for (int k = 0; k < fc.count; ++k)
                if (fc.v[k] < vBest) { vBest = fc.v[k]; lagBest = fc.lag[k]; }

            auto* bp = &back[i * (std::size_t) kStates];
            for (int s = 0; s < kStates; ++s) next[s] = kInf;

            // unvoiced
            {
                float best = cost[kUnvoiced];
                int arg = kUnvoiced;
                for (int p = 0; p < prevCount; ++p)
                    if (cost[p] + kSwitchCost < best) { best = cost[p] + kSwitchCost; arg = p; }
                next[kUnvoiced] = best + kObsScale * kVoicingThreshold;
                bp[kUnvoiced] = (std::uint8_t) arg;
            }
            for (int s = 0; s < fc.count; ++s)
            {
                float best = cost[kUnvoiced] + kSwitchCost;
                int arg = kUnvoiced;
                for (int p = 0; p < prevCount; ++p)
                {
                    const float jump = std::abs (fc.st[s] - prev->st[p]);
                    const float c = cost[p] + std::min (kJumpMax, kJumpPerSemitone * std::max (0.0f, jump - kJumpFree));
                    if (c < best) { best = c; arg = p; }
                }
                float obs = fc.v[s] + kOctaveBias * std::log2 (fc.lag[s] / lagBest);
                if (rangeCentre > 0.0f) obs += kRangePenalty * std::max (0.0f, std::abs (fc.st[s] - rangeCentre) - 12.0f) / 12.0f;
                next[s] = best + kObsScale * obs;
                bp[s] = (std::uint8_t) arg;
            }
            for (int s = 0; s < kStates; ++s) cost[s] = next[s];
            prevCount = fc.count;
            prev = &fc;
        }

        int s = kUnvoiced;
        float best = cost[kUnvoiced];
        for (int k = 0; k < prevCount; ++k)
            if (cost[k] < best) { best = cost[k]; s = k; }
        for (std::size_t i = frames; i-- > 0;)
        {
            state[i] = s;
            s = back[i * (std::size_t) kStates + (std::size_t) s];
        }
    };

    viterbi (0.0f);
    {
        // A voice stays within a limited range. Take the median of the first pass as its centre and decode again
        // with far-away pitches penalised (removes whistly consonants "sung" three octaves up and the like).
        std::vector<float> sung;
        for (std::size_t i = 0; i < frames; ++i)
            if (state[i] != kUnvoiced) sung.push_back (cands[i].st[state[i]]);
        if (double (sung.size()) * pt.hopSeconds >= 0.5)
        {
            std::nth_element (sung.begin(), sung.begin() + (long) sung.size() / 2, sung.end());
            viterbi (sung[sung.size() / 2]);
        }
    }

    // drop voiced blips shorter than ~23 ms
    for (std::size_t i = 0; i < frames;)
    {
        if (state[i] == kUnvoiced) { ++i; continue; }
        std::size_t j = i;
        while (j < frames && state[j] != kUnvoiced) ++j;
        if (j - i < 4)
            for (std::size_t k = i; k < j; ++k) state[k] = kUnvoiced;
        i = j;
    }
    if (! progress (0.82f)) return false;

    // ---- 4. full-rate refinement ------------------------------------------------------------------
    const float* x = lp.data() + margin; // x[-margin .. n + margin) is valid
    const int stride = std::max (1, factor / 2);
    const auto diffAt = [&] (long centre, long tau, long w) -> double
    {
        const float* a = x + centre - w / 2 - tau / 2;
        const float* b = a + tau;
        // 1 - normalised cross-correlation of the two windows one period apart. Unlike the plain difference it
        // does not care about the level changing from one period to the next (attacks, releases).
        double pq = 0.0, pp = 0.0, qq = 0.0;
        for (long j = 0; j < w; j += stride)
        {
            const double p = a[j], q = b[j];
            pq += p * q;
            pp += p * p;
            qq += q * q;
        }
        return 1.0 - pq / (std::sqrt (pp * qq) + 1.0e-20);
    };

    for (std::size_t i = 0; i < frames; ++i)
    {
        if ((i & 255) == 0 && ! progress (0.82f + 0.18f * float (i) / float (frames))) return false;

        const auto& fc = cands[i];
        float vBest = 1.0f;
        for (int k = 0; k < fc.count; ++k) vBest = std::min (vBest, fc.v[k]);

        if (state[i] == kUnvoiced)
        {
            pt.midi[i] = 0.0f;
            pt.voiced[i] = std::clamp (1.0f - vBest / (2.0f * kVoicingThreshold), 0.0f, 0.45f);
            continue;
        }

        const double coarse = double (fc.lag[state[i]]) * factor;
        const long centre = std::min ((long) i * hop, n - 1);
        const long w = std::clamp ((long) std::lround (2.5 * coarse), (long) std::lround (0.012 * sr), maxWinFull);
        long tau = std::clamp ((long) std::lround (coarse), 2L, maxLagFull - 2);
        const long lo = std::max (2L, (long) std::floor (coarse * 0.92) - 2), hi = std::min (maxLagFull - 2, (long) std::ceil (coarse * 1.08) + 2);

        double dm = diffAt (centre, tau - 1, w), d0 = diffAt (centre, tau, w), dp = diffAt (centre, tau + 1, w);
        while (tau > lo && dm < d0 && dm <= dp) { --tau; dp = d0; d0 = dm; dm = diffAt (centre, tau - 1, w); }
        while (tau < hi && dp < d0 && dp < dm) { ++tau; dm = d0; d0 = dp; dp = diffAt (centre, tau + 1, w); }

        double period = double (tau);
        const double denom = dm - 2.0 * d0 + dp;
        if (denom > 1.0e-15 && d0 <= dm && d0 <= dp) period += std::clamp (0.5 * (dm - dp) / denom, -0.5, 0.5);
        else period = coarse;

        pt.midi[i] = float (hzToMidi (sr / period));
        pt.voiced[i] = std::clamp (1.0f - fc.v[state[i]] / (2.0f * kVoicingThreshold), 0.5f, 1.0f);
        pt.sibilance[i] *= 0.4f;
    }
    return progress (1.0f);
}
} // namespace vm::analysis
