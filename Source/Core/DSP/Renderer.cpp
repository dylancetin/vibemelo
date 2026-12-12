// STUB. Replaced by the real resynthesis implementation. Plays the source audio unmodified.
#include "Renderer.h"

namespace vm
{
struct PreparedSource
{
    std::shared_ptr<const AudioData> audio;
};

std::shared_ptr<const PreparedSource> prepareSource (std::shared_ptr<const AudioData> audio, std::shared_ptr<const PitchTrack>)
{
    auto p = std::make_shared<PreparedSource>();
    p->audio = std::move (audio);
    return p;
}

bool renderTrack (const RenderRequest& r, std::vector<std::vector<float>>& out, const std::function<bool()>&)
{
    const auto n = (std::size_t) std::llround ((r.endTime - r.startTime) * r.sampleRate);
    const auto& audio = *r.source->audio;
    out.assign (audio.numChannels(), std::vector<float> (n, 0.0f));
    for (std::size_t ch = 0; ch < audio.numChannels(); ++ch)
        for (std::size_t i = 0; i < n; ++i)
        {
            const double srcTime = r.startTime + double (i) / r.sampleRate - r.trackOffset;
            const auto idx = (long long) std::llround (srcTime * audio.sampleRate);
            if (idx >= 0 && idx < (long long) audio.numFrames())
                out[ch][i] = audio.channels[ch][(std::size_t) idx];
        }
    return true;
}
} // namespace vm
