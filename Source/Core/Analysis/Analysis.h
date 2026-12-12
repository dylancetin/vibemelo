// Audio analysis entry points (contract). Implementations live in Source/Core/Analysis.
#pragma once
#include "Core/Model/Types.h"
#include <functional>

namespace vm
{
/** Called with progress 0..1. Return false to cancel; the analysis then returns early with whatever it has. */
using ProgressFn = std::function<bool (float)>;

struct AnalysisOptions
{
    Algorithm algorithm = Algorithm::Melodic;
    float minHz = 60.0f;
    float maxHz = 1400.0f;
    bool detectSibilants = true;
};

struct AnalysisResult
{
    std::shared_ptr<const PitchTrack> pitch;
    /** Notes covering the audio, sorted, non-overlapping, ids 0 (the caller assigns ids), start/end == srcStart/srcEnd
        (the caller adds the track offset), edit parameters at defaults. */
    std::vector<Note> notes;
    bool cancelled = false;
};

/** Detects pitch, splits the audio into notes. Thread-safe, blocking, no shared state. */
AnalysisResult analyzeAudio (const AudioData&, const AnalysisOptions& = {}, const ProgressFn& = {});

/** Recomputes detectedPitch / detectedRms / detectedPeak of a note from its source slice (after split, merge, boundary move). */
void measureNote (const AudioData&, const PitchTrack&, Note&);

struct KeyEstimate
{
    Scale scale;            // best major or minor key
    float confidence = 0.0f; // 0..1
    /** How far the notes sit from the 440 Hz equal-tempered grid on average, -50..+50 cents (a take recorded to a
        detuned instrument or tape). The key is estimated relative to this offset. */
    float tuningOffsetCents = 0.0f;
};
/** Estimates the key from the notes of the given tracks (duration-weighted pitch-class profile). */
KeyEstimate detectKey (const std::vector<const Track*>&);

/** Estimates chords from the notes of the given tracks, one or more per bar, on the tempo map's grid. */
std::vector<ChordEvent> detectChords (const std::vector<const Track*>&, const TempoMap&);

struct TempoEstimate
{
    double bpm = 120.0;
    double firstBeatSeconds = 0.0; // position of a downbeat candidate
    float confidence = 0.0f;
};
TempoEstimate detectTempo (const AudioData&);
} // namespace vm
