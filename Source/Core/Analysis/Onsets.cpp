// Onset strength (spectral flux), onset picking and tempo estimation.
#include "AnalysisInternal.h"
#include "Fft.h"
#include <algorithm>
#include <cmath>

namespace vm
{
namespace analysis
{
bool onsetStrength (const std::vector<float>& mono, double sr, int hop, OnsetEnvelope& out, const Progress& progress)
{
    constexpr double kPi = 3.14159265358979323846;
    const long n = (long) mono.size();
    const std::size_t frames = frameCount (mono.size(), hop);
    const Fft fft (Fft::nextPow2 ((std::size_t) std::lround (0.02 * sr)));
    const long N = (long) fft.size();
    const std::size_t bins = (std::size_t) N / 2;

    out.hopSeconds = double (hop) / sr;
    // With the compressed magnitudes used here the flux peaks in the frame centred on a transient (measured on
    // clicks and decaying noise hits), so there is nothing to compensate.
    out.latencySeconds = 0.0;
    out.strength.assign (frames, 0.0f);

    std::vector<double> window ((std::size_t) N), re ((std::size_t) N), im ((std::size_t) N);
    for (long k = 0; k < N; ++k) window[(std::size_t) k] = 0.5 - 0.5 * std::cos (2.0 * kPi * (k + 0.5) / N);
    std::vector<float> prev (bins, 0.0f), cur (bins);
    const double gain = 100.0 / double (N) * 4.0; // magnitude of a full-scale sine ~ 200 before compression

    for (std::size_t i = 0; i < frames; ++i)
    {
        if ((i & 127) == 0 && ! progress (float (i) / float (frames))) return false;
        const long start = (long) i * hop - N / 2;
        for (long k = 0; k < N; ++k)
        {
            const long idx = start + k;
            re[(std::size_t) k] = idx >= 0 && idx < n ? window[(std::size_t) k] * mono[(std::size_t) idx] : 0.0;
            im[(std::size_t) k] = 0.0;
        }
        fft.forward (re.data(), im.data());
        float flux = 0.0f;
        for (std::size_t k = 1; k < bins; ++k)
        {
            cur[k] = float (std::log1p (gain * std::sqrt (re[k] * re[k] + im[k] * im[k])));
            flux += std::max (0.0f, cur[k] - prev[k]);
        }
        out.strength[i] = i == 0 ? 0.0f : flux / float (bins);
        std::swap (cur, prev);
    }
    return true;
}

std::vector<double> pickOnsets (const OnsetEnvelope& env)
{
    std::vector<double> onsets;
    const auto& s = env.strength;
    const long n = (long) s.size();
    if (n < 3) return onsets;
    const float peak = *std::max_element (s.begin(), s.end());
    if (peak <= 0.0f) return onsets;

    const long reach = std::max (1L, std::lround (0.03 / env.hopSeconds));
    const long medianReach = std::max (2L, std::lround (0.1 / env.hopSeconds));
    const long minGap = std::max (1L, std::lround (0.05 / env.hopSeconds));
    std::vector<float> local;
    long lastFrame = -minGap - 1;
    float lastValue = 0.0f;

    for (long i = 1; i + 1 < n; ++i)
    {
        const float v = s[(std::size_t) i];
        if (v < 0.08f * peak) continue;
        bool isMax = true;
        for (long k = std::max (0L, i - reach); k <= std::min (n - 1, i + reach) && isMax; ++k)
            isMax = s[(std::size_t) k] < v || k == i || (s[(std::size_t) k] == v && k > i);
        if (! isMax) continue;

        local.assign (s.begin() + std::max (0L, i - medianReach), s.begin() + std::min (n, i + medianReach + 1));
        std::nth_element (local.begin(), local.begin() + (long) local.size() / 2, local.end());
        if (v < 2.0f * local[local.size() / 2] + 0.02f * peak) continue;

        if (i - lastFrame < minGap)
        {
            if (v <= lastValue) continue;
            onsets.pop_back(); // the stronger of two close peaks wins
        }
        onsets.push_back (std::max (0.0, double (i) * env.hopSeconds + env.latencySeconds));
        lastFrame = i;
        lastValue = v;
    }
    return onsets;
}
} // namespace analysis

TempoEstimate detectTempo (const AudioData& audio)
{
    using namespace analysis;
    TempoEstimate result;
    if (audio.numFrames() == 0 || audio.sampleRate <= 0.0) return result;

    const auto mono = mixToMono (audio);
    OnsetEnvelope env;
    const ProgressFn none;
    onsetStrength (mono, audio.sampleRate, hopSamples (audio.sampleRate), env, Progress { none });

    auto& s = env.strength;
    const long n = (long) s.size();
    const double hop = env.hopSeconds;
    const long lagMin = (long) std::floor (60.0 / 180.0 / hop), lagMax = (long) std::ceil (60.0 / 60.0 / hop);
    if (n < lagMax + 8) return result;

    double mean = 0.0;
    for (float v : s) mean += v;
    mean /= double (n);
    std::vector<float> e ((std::size_t) n);
    for (long i = 0; i < n; ++i) e[(std::size_t) i] = float (s[(std::size_t) i] - mean);

    // unbiased autocorrelation up to 4 beats of the slowest tempo (as far as the signal allows)
    const long maxLag = std::min (n / 2, 4 * lagMax + 4);
    std::vector<double> acf ((std::size_t) maxLag + 2, 0.0);
    for (long lag = 0; lag <= maxLag + 1 && lag < n; ++lag)
    {
        double acc = 0.0;
        for (long i = 0; i + lag < n; ++i) acc += double (e[(std::size_t) i]) * double (e[(std::size_t) (i + lag)]);
        acf[(std::size_t) lag] = acc / double (n - lag);
    }
    if (acf[0] <= 0.0) return result;

    // best beat period, with a mild preference for tempi around 120 bpm
    long bestLag = -1;
    double bestScore = -1.0e9;
    for (long lag = std::max (2L, lagMin); lag <= std::min (lagMax, maxLag); ++lag)
    {
        if (! (acf[(std::size_t) lag] >= acf[(std::size_t) lag - 1] && acf[(std::size_t) lag] >= acf[(std::size_t) lag + 1])) continue;
        const double bpm = 60.0 / (double (lag) * hop);
        const double octaves = std::log2 (bpm / 120.0);
        const double score = acf[(std::size_t) lag] / acf[0] * std::exp (-0.5 * octaves * octaves / (0.9 * 0.9));
        if (score > bestScore) { bestScore = score; bestLag = lag; }
    }
    if (bestLag < 0) return result;

    const auto peakNear = [&] (double centre, long reach) -> double // interpolated acf peak position, or < 0
    {
        const long c = std::lround (centre);
        long arg = -1;
        for (long k = std::max (1L, c - reach); k <= std::min (maxLag, c + reach); ++k)
            if (arg < 0 || acf[(std::size_t) k] > acf[(std::size_t) arg]) arg = k;
        if (arg < 1 || arg > maxLag) return -1.0;
        const double a = acf[(std::size_t) arg - 1], b = acf[(std::size_t) arg], cc = acf[(std::size_t) arg + 1];
        const double denom = a - 2.0 * b + cc;
        return double (arg) + (denom < -1.0e-18 ? std::clamp (0.5 * (a - cc) / denom, -0.5, 0.5) : 0.0);
    };

    double period = peakNear (double (bestLag), 1);
    if (period <= 0.0) period = double (bestLag);
    for (int k = 2; k <= 8 && period * k + 3 <= double (maxLag); ++k) // multiples sharpen the estimate
    {
        const double p = peakNear (period * k, 2);
        if (p > 0.0 && acf[(std::size_t) std::lround (p)] > 0.3 * acf[(std::size_t) bestLag]) period = p / k;
    }

    result.bpm = 60.0 / (period * hop);
    result.confidence = float (std::clamp (acf[(std::size_t) bestLag] / acf[0], 0.0, 1.0));

    // beat phase: the offset whose grid collects the most onset strength
    const auto at = [&] (double pos) -> double
    {
        const long i = std::lround (pos);
        return i >= 0 && i < n ? double (s[(std::size_t) i]) : 0.0;
    };
    double bestPhase = 0.0, bestSum = -1.0;
    for (double phase = 0.0; phase < period; phase += 0.5)
    {
        double sum = 0.0;
        for (double pos = phase; pos < double (n); pos += period) sum += at (pos);
        if (sum > bestSum) { bestSum = sum; bestPhase = phase; }
    }
    // first grid point that actually carries an onset
    const float peak = *std::max_element (s.begin(), s.end());
    double first = bestPhase;
    for (double pos = bestPhase; pos < double (n); pos += period)
    {
        const double v = std::max ({ at (pos - 1.0), at (pos), at (pos + 1.0) });
        if (v >= 0.25 * double (peak)) { first = pos; break; }
    }
    result.firstBeatSeconds = std::max (0.0, first * hop + env.latencySeconds);
    return result;
}
} // namespace vm
