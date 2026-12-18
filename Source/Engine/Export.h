// Offline rendering of a document: to memory or to an audio file. Blocking; any thread, on a document copy.
#pragma once
#include "AudioFileIO.h"
#include "EngineTypes.h"
#include "RenderCache.h"

namespace vm
{
struct ExportOptions
{
    juce::File file;
    AudioFileFormat format = AudioFileFormat::Wav;
    double sampleRate = 0.0; // 0 = the sample rate of the (first) source audio
    int bitDepth = 24;       // 16, 24, or 32 (float, Wav only)

    /** 0 = the mix of all tracks (stereo; track gain, pan, mute, solo and masterGainDb applied).
        Otherwise that track alone with its own channel count, before gain / pan / mute. */
    TrackId track = 0;
    double startTime = 0.0;
    double endTime = -1.0; // < 0 = to the end of the document (or of the track)
    float masterGainDb = 0.0f;
};

/** Output sample rate an export with these options will use. */
double resolveExportSampleRate (const Document&, const ExportOptions&);

/**
    Renders [startTime, endTime) in pieces and hands each piece to sink (channel pointers, number of frames).
    track 0 = stereo mix, otherwise one track (see ExportOptions::track). Tracks that are not analysed yet are
    silent, as in playback. progress may cancel by returning false; sink may stop by returning false.
    sources (optional) avoids preparing sources the engine already prepared. extras (optional) give the tracks'
    material (TrackExtra::material), so that notes fade at its edges as in playback.
*/
juce::Result renderOffline (const Document&, TrackId track, double sampleRate, double startTime, double endTime, float masterGainDb,
                            const std::function<bool (const float* const* channels, int numChannels, int numFrames)>& sink,
                            const ProgressFn& progress = {}, SourceCache* sources = nullptr,
                            const std::map<TrackId, TrackExtra>* extras = nullptr);

/** Renders into memory. */
juce::Result renderOffline (const Document&, TrackId track, double sampleRate, double startTime, double endTime,
                            std::vector<std::vector<float>>& out, const ProgressFn& progress = {}, SourceCache* sources = nullptr,
                            const std::map<TrackId, TrackExtra>* extras = nullptr);

/** Renders into a file. On failure or cancel the partial file is removed. */
juce::Result exportAudio (const Document&, const ExportOptions&, const ProgressFn& progress = {}, SourceCache* sources = nullptr,
                         const std::map<TrackId, TrackExtra>* extras = nullptr);
} // namespace vm
