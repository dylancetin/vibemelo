// Per-track data the renderer precomputes once (definition of the opaque vm::PreparedSource).
// Internal to Source/Core/DSP; other modules only see the forward declaration in Renderer.h.
#pragma once
#include "Core/Model/Types.h"
#include <cstdint>

namespace vm
{
/** Kind of an analysis mark. Marks cut the source into grains; consecutive marks are one "period" apart. */
enum class MarkKind : std::uint8_t
{
    Noise = 0,    // unpitched material on a regular ~5 ms grid: grains are taken from anywhere
    Periodic = 1, // waveform-similar spacing found without a trusted pitch: grains stay on the marks, pitch is not shifted
    Voiced = 2    // pitch-synchronous mark confirmed against the waveform: grains stay on the marks, pitch can be shifted
};

struct PreparedSource
{
    std::shared_ptr<const AudioData> audio;
    std::shared_ptr<const PitchTrack> pitch;
    double sampleRate = 44100.0;
    std::int64_t numFrames = 0;

    // Analysis marks in source samples (voiced marks are placed with sub-sample precision), strictly
    // ascending. They start before sample 0 and end after the last sample, so every source position lies
    // inside an interval.
    std::vector<double> marks;
    std::vector<MarkKind> markKind;
    double maxInterval = 1.0;

    // Envelopes on a coarse grid of envHop samples (cell i covers [i * envHop, (i + 1) * envHop)).
    int envHop = 64;
    std::vector<float> env;         // smoothed RMS (about 10 ms)
    std::vector<float> stretch;     // 0..1: how freely the cell may be time-stretched (0 on transients)
    std::vector<double> stretchCum; // integral of stretch in samples; size cells + 1
    std::vector<double> powerCum;   // running sum of the squared samples (mean over channels); size cells + 1

    /** Index i with marks[i] <= s < marks[i + 1], clamped to a valid interval. */
    std::size_t intervalAt (double s) const;
    /** Integral of the stretch weight from source sample 0 to s (weight 1 outside the audio). */
    double stretchIntegral (double s) const;
    float stretchAtCell (std::int64_t cell) const
    {
        return cell >= 0 && cell < (std::int64_t) stretch.size() ? stretch[(std::size_t) cell] : 1.0f;
    }
    float envAt (double s) const;
    /** Sum of the squared source samples (mean over channels) from sample 0 to s. */
    double powerIntegral (double s) const;
};
} // namespace vm
