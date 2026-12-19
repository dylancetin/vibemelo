#include "Activity.h"
#include <algorithm>
#include <cmath>

namespace vm
{
std::vector<SourceRange> audibleRanges (const AudioData& audio, double from, double to, const ActivityOptions& o)
{
    std::vector<SourceRange> out;
    const double sr = audio.sampleRate;
    const auto frames = (std::int64_t) audio.numFrames();
    if (! (sr > 0.0) || frames == 0) return out;
    const auto first = std::clamp<std::int64_t> ((std::int64_t) std::floor (from * sr), 0, frames);
    const auto last = std::clamp<std::int64_t> ((std::int64_t) std::ceil (to * sr), 0, frames);
    if (last <= first) return out;

    const float threshold = float (std::pow (10.0, o.thresholdDb / 20.0));
    const auto window = std::max<std::int64_t> (1, (std::int64_t) std::llround (o.window * sr));
    std::int64_t runStart = -1, runEnd = -1; // the audible stretch being built (samples)
    for (std::int64_t w = first; w < last; w += window)
    {
        const auto end = std::min (last, w + window);
        bool loud = false;
        for (const auto& ch : audio.channels)
        {
            for (std::int64_t i = w; i < end && ! loud; ++i) loud = std::abs (ch[std::size_t (i)]) >= threshold;
            if (loud) break;
        }
        if (! loud) continue;
        if (runStart >= 0 && double (w - runEnd) / sr < o.minGap)
            runEnd = end;
        else
        {
            if (runStart >= 0) out.push_back ({ double (runStart) / sr, double (runEnd) / sr });
            runStart = w;
            runEnd = end;
        }
    }
    if (runStart >= 0) out.push_back ({ double (runStart) / sr, double (runEnd) / sr });

    // pad, clip and merge what the padding joined
    const double lo = double (first) / sr, hi = double (last) / sr;
    std::vector<SourceRange> merged;
    for (auto r : out)
    {
        r.start = std::max (lo, r.start - o.pad);
        r.end = std::min (hi, r.end + o.pad);
        if (! merged.empty() && r.start <= merged.back().end) merged.back().end = std::max (merged.back().end, r.end);
        else merged.push_back (r);
    }
    return merged;
}
} // namespace vm

namespace vm
{
namespace
{
/** How a window of the pass compares with the earlier audio under it. */
enum class Window
{
    Same,      // the same samples (within rounding)
    FadedCopy, // a gain (0..1) times the earlier audio, or silence where the earlier audio has sound
    Other      // other audio, or no earlier material there
};
} // namespace

PassExtent trimHostFades (const AudioData& pass, const AudioData& earlier, std::int64_t offset, const std::vector<SourceRange>& material,
                          double maxSeconds)
{
    const auto frames = (std::int64_t) pass.numFrames();
    PassExtent whole { 0, frames };
    const double sr = pass.sampleRate;
    if (frames == 0 || pass.numChannels() == 0 || earlier.numChannels() == 0 || ! (sr > 0.0) || earlier.sampleRate != sr) return whole;
    const auto earlierFrames = (std::int64_t) earlier.numFrames();
    const int window = std::max (8, (int) std::lround (0.001 * sr));
    const auto limit = std::min (frames / 2, (std::int64_t) std::llround (maxSeconds * sr));

    const auto hasMaterial = [&] (std::int64_t a, std::int64_t b) // earlier frames [a, b)
    {
        if (a < 0 || b > earlierFrames) return false;
        if (material.empty()) return true;
        for (const auto& m : material)
            if (m.start * sr <= double (a) + 0.5 && double (b) - 0.5 <= m.end * sr) return true;
        return false;
    };
    const auto classify = [&] (std::int64_t a) // pass frames [a, a + window)
    {
        if (! hasMaterial (a + offset, a + window + offset)) return Window::Other;
        double pp = 0.0, ee = 0.0, pe = 0.0, diff = 0.0;
        for (std::size_t c = 0; c < pass.numChannels(); ++c)
        {
            const auto& p = pass.channels[c];
            const auto& e = earlier.channels[std::min (c, earlier.numChannels() - 1)];
            for (std::int64_t i = a; i < a + window; ++i)
            {
                const double x = p[std::size_t (i)], y = e[std::size_t (i + offset)];
                pp += x * x;
                ee += y * y;
                pe += x * y;
                diff += (x - y) * (x - y);
            }
        }
        if (diff <= 1.0e-8 * ee || (ee == 0.0 && pp == 0.0)) return Window::Same;
        if (ee < 1.0e-12) return Window::Other; // sound recorded over silence
        const double g = pe / ee;
        const double residual = pp - 2.0 * g * pe + g * g * ee; // of the pass after taking g times the earlier audio away
        if (g > -0.01 && g < 1.01 && residual <= 0.02 * ee) return Window::FadedCopy; // (a short fade changes a lot in 1 ms)
        return Window::Other;
    };
    const auto silentFrame = [&] (std::int64_t i)
    {
        return std::all_of (pass.channels.begin(), pass.channels.end(), [i] (const std::vector<float>& c) { return c[std::size_t (i)] == 0.0f; });
    };
    // From one end inwards: a short digital silence, faded copies, then the same audio. Returns the trimmed end, or
    // the end itself. (A long silence is the host playing silence there, e.g. a region cut short: that stays.)
    const auto maxSilence = (std::int64_t) std::llround (0.1 * sr);
    const auto trim = [&] (bool atEnd)
    {
        const std::int64_t edge = atEnd ? frames : 0;
        std::int64_t zeros = 0;
        while (zeros <= maxSilence && zeros < limit && silentFrame (atEnd ? frames - 1 - zeros : zeros)) ++zeros;
        if (zeros > maxSilence) return edge;
        if (zeros > 0 && ! (atEnd ? hasMaterial (frames - zeros + offset, frames + offset) : hasMaterial (offset, zeros + offset))) return edge;
        bool faded = zeros > 0;
        for (std::int64_t k = zeros; k + window <= limit; k += window)
        {
            const auto a = atEnd ? frames - k - window : k;
            const auto w = classify (a);
            if (w == Window::Same) return faded ? (atEnd ? a + window : a) : edge;
            if (w == Window::Other) break;
            faded = true;
        }
        return edge;
    };
    const auto to = trim (true), from = trim (false);
    if (to - from < window) return whole;
    return { from, to };
}
} // namespace vm
