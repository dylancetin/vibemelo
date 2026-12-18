#include "Export.h"
#include <algorithm>
#include <cmath>

namespace vm
{
double resolveExportSampleRate (const Document& doc, const ExportOptions& options)
{
    if (options.sampleRate > 0.0) return options.sampleRate;
    if (const auto* t = doc.findTrack (options.track))
        if (t->audio != nullptr) return t->audio->sampleRate;
    for (const auto& t : doc.tracks)
        if (t.audio != nullptr) return t.audio->sampleRate;
    return 44100.0;
}

juce::Result renderOffline (const Document& doc, TrackId trackId, double sampleRate, double startTime, double endTime, float masterGainDb,
                            const std::function<bool (const float* const*, int, int)>& sink,
                            const ProgressFn& progress, SourceCache* sources,
                            const std::map<TrackId, TrackExtra>* extras)
{
    if (! (sampleRate > 0.0)) return juce::Result::fail ("Invalid sample rate");
    const Track* single = trackId != 0 ? doc.findTrack (trackId) : nullptr;
    if (trackId != 0 && single == nullptr) return juce::Result::fail ("Track not found");
    if (endTime < 0.0) endTime = single != nullptr ? single->endTime() : doc.endTime();
    if (endTime < startTime) endTime = startTime;

    struct Item
    {
        const Track* track = nullptr;
        std::shared_ptr<const PreparedSource> source;
        std::vector<SourceRange> material;
        StereoGain gain;
    };
    SourceCache localSources;
    if (sources == nullptr) sources = &localSources;
    const bool anySolo = anyTrackSoloed (doc);
    std::vector<Item> items;
    for (const auto& t : doc.tracks)
    {
        if (single != nullptr && &t != single) continue;
        if (t.audio == nullptr || t.pitch == nullptr) continue;
        Item item;
        item.track = &t;
        item.gain = trackMixGain (t, anySolo);
        if (single == nullptr && item.gain.left == 0.0f && item.gain.right == 0.0f) continue;
        item.source = sources->get (t.audio, t.pitch);
        item.material = renderMaterial (extras, t.id);
        if (item.source != nullptr) items.push_back (std::move (item));
    }

    const int outChannels = single != nullptr ? int (std::max<std::size_t> (1, single->audio != nullptr ? single->audio->numChannels() : 1)) : 2;
    const auto firstSample = (std::int64_t) std::llround (startTime * sampleRate);
    const auto lastSample = (std::int64_t) std::llround (endTime * sampleRate);
    const auto master = float (dbToGain (double (masterGainDb)));
    constexpr std::int64_t chunk = 1 << 15;
    std::vector<std::vector<float>> mix;
    mix.assign (static_cast<std::size_t> (outChannels), std::vector<float> (static_cast<std::size_t> (chunk), 0.0f));
    std::vector<std::vector<float>> rendered;
    std::vector<const float*> pointers (static_cast<std::size_t> (outChannels));
    bool cancelled = false;
    const std::function<bool()> shouldCancel = [&] { return cancelled; };

    for (std::int64_t pos = firstSample; pos < lastSample; pos += chunk)
    {
        const auto n = std::min (chunk, lastSample - pos);
        for (auto& c : mix) std::fill_n (c.begin(), n, 0.0f);
        for (const auto& item : items)
        {
            RenderRequest request;
            request.source = item.source.get();
            request.notes = &item.track->notes;
            request.removedSource = &item.track->removedSource;
            request.material = &item.material;
            request.trackOffset = item.track->offset;
            request.startTime = double (pos) / sampleRate;
            request.endTime = double (pos + n) / sampleRate;
            request.sampleRate = sampleRate;
            if (! renderTrack (request, rendered, shouldCancel) || rendered.empty()) return juce::Result::fail ("Rendering failed");
            for (int c = 0; c < outChannels; ++c)
            {
                const auto& src = rendered[std::min (std::size_t (c), rendered.size() - 1)];
                const auto count = std::min (std::size_t (n), src.size());
                const float g = single != nullptr ? 1.0f : (c == 0 ? item.gain.left : item.gain.right) * master;
                auto& dst = mix[std::size_t (c)];
                for (std::size_t i = 0; i < count; ++i) dst[i] += src[i] * g;
            }
        }
        for (int c = 0; c < outChannels; ++c) pointers[std::size_t (c)] = mix[std::size_t (c)].data();
        if (! sink (pointers.data(), outChannels, int (n))) return juce::Result::fail ("Writing failed");
        if (progress && ! progress (float (double (pos + n - firstSample) / double (std::max<std::int64_t> (1, lastSample - firstSample)))))
            return juce::Result::fail ("Cancelled");
    }
    if (progress) progress (1.0f);
    return juce::Result::ok();
}

juce::Result renderOffline (const Document& doc, TrackId track, double sampleRate, double startTime, double endTime,
                            std::vector<std::vector<float>>& out, const ProgressFn& progress, SourceCache* sources,
                            const std::map<TrackId, TrackExtra>* extras)
{
    out.clear();
    return renderOffline (doc, track, sampleRate, startTime, endTime, 0.0f,
                          [&out] (const float* const* channels, int numChannels, int numFrames)
                          {
                              out.resize (std::size_t (numChannels));
                              for (int c = 0; c < numChannels; ++c)
                                  out[std::size_t (c)].insert (out[std::size_t (c)].end(), channels[c], channels[c] + numFrames);
                              return true;
                          },
                          progress, sources, extras);
}

juce::Result exportAudio (const Document& doc, const ExportOptions& options, const ProgressFn& progress, SourceCache* sources,
                          const std::map<TrackId, TrackExtra>* extras)
{
    const double rate = resolveExportSampleRate (doc, options);
    const Track* single = options.track != 0 ? doc.findTrack (options.track) : nullptr;
    if (options.track != 0 && single == nullptr) return juce::Result::fail ("Track not found");
    const int channels = single != nullptr ? int (std::max<std::size_t> (1, single->audio != nullptr ? single->audio->numChannels() : 1)) : 2;

    juce::String error;
    auto writer = createAudioFileWriter (options.file, options.format, rate, channels, options.bitDepth, error);
    if (writer == nullptr) return juce::Result::fail (error);
    auto result = renderOffline (doc, options.track, rate, options.startTime, options.endTime, options.masterGainDb,
                                 [&writer] (const float* const* data, int numChannels, int numFrames)
                                 { return writer->writeFromFloatArrays (data, numChannels, numFrames); },
                                 progress, sources, extras);
    writer.reset();
    if (result.failed()) options.file.deleteFile();
    return result;
}
} // namespace vm
