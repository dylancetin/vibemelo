// Internal pieces of the analysis implementation. Not part of the contract; include Analysis.h from outside.
#pragma once
#include "Core/Analysis/Analysis.h"
#include <vector>

namespace vm::analysis
{
/** Maps a sub-range of 0..1 onto the caller's progress callback. Returns false when cancelled. */
struct Progress
{
    const ProgressFn& fn;
    float lo = 0.0f, hi = 1.0f;
    bool operator() (float f) const { return ! fn || fn (lo + (hi - lo) * f); }
    Progress sub (float a, float b) const { return { fn, lo + (hi - lo) * a, lo + (hi - lo) * b }; }
};

/** Average of all channels. */
std::vector<float> mixToMono (const AudioData&);

/** Analysis hop in samples (about 5.8 ms; 256 at 44.1 kHz). */
int hopSamples (double sampleRate);
/** Number of analysis frames for a signal: frame i is centred at sample i * hop. */
std::size_t frameCount (std::size_t numSamples, int hop);

/** Hann-weighted mean square of each frame (window centred on the frame, zero padded at the ends). */
std::vector<float> frameMeanSquare (const std::vector<float>& x, int hop, std::size_t frames, int window);

/** Fills hopSeconds and rms and sizes the other arrays (zeros). */
void initPitchTrack (PitchTrack&, const std::vector<float>& mono, double sampleRate);

/** Monophonic pitch tracking: fills midi, voiced, sibilance of an initialised track. Returns false if cancelled. */
bool trackPitch (const std::vector<float>& mono, double sampleRate, const AnalysisOptions&, PitchTrack&, const Progress&);

/** Splits an analysed melodic track into notes (times and kind only; measure them afterwards). */
std::vector<Note> segmentMelodic (const PitchTrack&, double duration, bool detectSibilants);

/** Robust pitch centre of the voiced frames in [firstFrame, lastFrame]; 0 if there are none. */
float pitchCentre (const PitchTrack&, long firstFrame, long lastFrame);

/** Spectral-flux onset strength. Frame i describes time i * hopSeconds + latencySeconds. */
struct OnsetEnvelope
{
    double hopSeconds = 0.0;
    double latencySeconds = 0.0;
    std::vector<float> strength;
};
bool onsetStrength (const std::vector<float>& mono, double sampleRate, int hop, OnsetEnvelope&, const Progress&);

/** Onset times (seconds) picked from an envelope. */
std::vector<double> pickOnsets (const OnsetEnvelope&);
} // namespace vm::analysis
