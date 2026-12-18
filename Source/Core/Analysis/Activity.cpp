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
