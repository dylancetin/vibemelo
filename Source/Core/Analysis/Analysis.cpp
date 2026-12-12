// STUB. Replaced by the real analysis implementation.
#include "Analysis.h"

namespace vm
{
AnalysisResult analyzeAudio (const AudioData& audio, const AnalysisOptions&, const ProgressFn&)
{
    AnalysisResult r;
    auto pt = std::make_shared<PitchTrack>();
    pt->hopSeconds = 256.0 / audio.sampleRate;
    const auto frames = (std::size_t) (audio.duration() / pt->hopSeconds) + 1;
    pt->midi.assign (frames, 60.0f);
    pt->voiced.assign (frames, 1.0f);
    pt->rms.assign (frames, 0.1f);
    pt->sibilance.assign (frames, 0.0f);
    r.pitch = pt;

    // one note per second so the rest of the app has something to show
    for (double t = 0.0; t < audio.duration(); t += 1.0)
    {
        Note n;
        n.srcStart = n.start = t;
        n.srcEnd = n.end = std::min (t + 1.0, audio.duration());
        n.detectedPitch = 60.0f;
        n.detectedRms = 0.1f;
        n.detectedPeak = 0.2f;
        r.notes.push_back (n);
    }
    return r;
}

void measureNote (const AudioData&, const PitchTrack&, Note&) {}
KeyEstimate detectKey (const std::vector<const Track*>&) { return {}; }
std::vector<ChordEvent> detectChords (const std::vector<const Track*>&, const TempoMap&) { return {}; }
TempoEstimate detectTempo (const AudioData&) { return {}; }
} // namespace vm
