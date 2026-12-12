// Helpers shared by the engine tests.
#pragma once
#include "Core/DSP/Renderer.h"
#include "Engine/Engine.h"
#include "TestKit.h"
#include <chrono>
#include <cmath>
#include <thread>

namespace vmtest
{
/** Deterministic test signal; different tags give clearly different audio. */
inline float signalAt (int tag, std::int64_t i)
{
    return 0.3f * std::sin (float (i) * 0.011f * float (tag)) + 0.1f * std::sin (float (i) * 0.37f + float (tag));
}

/** A short sung-like melody (harmonic tones of 0.34 s separated by short silences), so the real analysis
    finds several pitched notes. Different tags give different melodies; channels differ in level. */
inline std::shared_ptr<vm::AudioData> makeAudio (double seconds, double sampleRate, int channels, int tag)
{
    auto a = std::make_shared<vm::AudioData>();
    a->sampleRate = sampleRate;
    const auto frames = (std::size_t) std::llround (seconds * sampleRate);
    std::vector<float> mono (frames, 0.0f);
    const double step = 0.42, tone = 0.34, twoPi = 6.283185307179586;
    double phase = 0.0;
    for (std::size_t i = 0; i < frames; ++i)
    {
        const double t = double (i) / sampleRate;
        const int k = int (t / step);
        const double local = t - double (k) * step;
        const double midi = 55.0 + double ((k * 5 + tag * 3) % 12);
        phase += twoPi * 440.0 * std::pow (2.0, (midi - 69.0) / 12.0) / sampleRate;
        if (local >= tone) continue;
        const double env = std::min ({ 1.0, local / 0.02, (tone - local) / 0.03 });
        double v = 0.0;
        for (int h = 1; h <= 6; ++h) v += std::sin (phase * h) / double (h);
        mono[i] = float (0.25 * env * v);
    }
    for (int c = 0; c < channels; ++c)
    {
        auto v = mono;
        const float g = 1.0f - 0.2f * float (c);
        for (auto& x : v) x *= g;
        a->channels.push_back (std::move (v));
    }
    return a;
}

/** Calls engine.update() until done() or the timeout; returns done(). */
template <typename Fn>
bool pumpUntil (vm::Engine& engine, Fn&& done, int timeoutMs = 20000)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (timeoutMs);
    for (;;)
    {
        engine.update();
        if (done()) return true;
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }
}

/** Waits until all analysis and rendering is finished. */
inline bool settle (vm::Engine& engine)
{
    return pumpUntil (engine, [&] { return ! engine.isAnalysing() && engine.pendingRenderWork() == 0; });
}

inline vm::Engine::Options manualOptions()
{
    vm::Engine::Options o;
    o.autoUpdate = false;
    return o;
}

inline juce::File tempDir()
{
    static const juce::File dir = [] {
        auto d = juce::File::getSpecialLocation (juce::File::tempDirectory)
                     .getChildFile ("vm_test_engine_" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()));
        d.createDirectory();
        return d;
    }();
    return dir;
}

/** What vm::renderTrack gives for a timeline sample range of a track, straight from the document. */
inline std::vector<std::vector<float>> renderDirect (const vm::Track& t, double sampleRate, std::int64_t start, int num)
{
    const auto source = vm::prepareSource (t.audio, t.pitch);
    vm::RenderRequest r;
    r.source = source.get();
    r.notes = &t.notes;
    r.trackOffset = t.offset;
    r.startTime = double (start) / sampleRate;
    r.endTime = double (start + num) / sampleRate;
    r.sampleRate = sampleRate;
    std::vector<std::vector<float>> out;
    vm::renderTrack (r, out);
    return out;
}

inline double maxDifference (const std::vector<float>& a, const std::vector<float>& b)
{
    if (a.size() != b.size()) return 1.0e9;
    double worst = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) worst = std::max (worst, double (std::abs (a[i] - b[i])));
    return worst;
}

inline double energy (const std::vector<float>& a)
{
    double e = 0.0;
    for (float v : a) e += double (v) * double (v);
    return e;
}

inline bool sameDocuments (const vm::Document& a, const vm::Document& b)
{
    if (a.tracks.size() != b.tracks.size() || a.nextId != b.nextId) return false;
    for (std::size_t i = 0; i < a.tracks.size(); ++i)
    {
        const auto& x = a.tracks[i];
        const auto& y = b.tracks[i];
        if (x.id != y.id || x.name != y.name || x.colour != y.colour || x.algorithm != y.algorithm || x.offset != y.offset
            || x.gainDb != y.gainDb || x.pan != y.pan || x.mute != y.mute || x.solo != y.solo || x.showAsReference != y.showAsReference)
            return false;
        if (! vm::notesEqual (x.notes, y.notes)) return false;
        if ((x.audio == nullptr) != (y.audio == nullptr) || (x.pitch == nullptr) != (y.pitch == nullptr)) return false;
        if (x.audio != nullptr && (x.audio->sampleRate != y.audio->sampleRate || x.audio->channels != y.audio->channels)) return false;
        if (x.pitch != nullptr
            && (x.pitch->hopSeconds != y.pitch->hopSeconds || x.pitch->midi != y.pitch->midi || x.pitch->voiced != y.pitch->voiced
                || x.pitch->rms != y.pitch->rms || x.pitch->sibilance != y.pitch->sibilance))
            return false;
    }
    if (a.tempo.tempos.size() != b.tempo.tempos.size() || a.tempo.tempos.front().bpm != b.tempo.tempos.front().bpm) return false;
    if (a.tempo.signatures.front().numerator != b.tempo.signatures.front().numerator) return false;
    if (a.scale.tonic != b.scale.tonic || a.scale.name != b.scale.name || a.scale.degreeCents != b.scale.degreeCents) return false;
    if (a.tuning.referenceHz != b.tuning.referenceHz || a.tuning.centsOffset != b.tuning.centsOffset) return false;
    if (a.chords.size() != b.chords.size()) return false;
    for (std::size_t i = 0; i < a.chords.size(); ++i)
        if (a.chords[i].startBeat != b.chords[i].startBeat || a.chords[i].root != b.chords[i].root || a.chords[i].quality != b.chords[i].quality
            || a.chords[i].bass != b.chords[i].bass)
            return false;
    return true;
}
} // namespace vmtest
