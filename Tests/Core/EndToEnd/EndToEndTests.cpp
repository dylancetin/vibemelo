// Real analysis + real resynthesis on the real vocal. Skipped when the file is not present.
// Set VM_E2E_OUT=<dir> to also write the renders as WAV for inspection.
#include "../Analysis/AnalysisTestHelpers.h"
#include "Core/Analysis/Analysis.h"
#include "Core/DSP/Renderer.h"
#include "TestKit.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <fstream>

using namespace vm;

namespace
{
void writeWav (const std::string& path, const std::vector<std::vector<float>>& ch, double rate)
{
    std::ofstream f (path, std::ios::binary);
    const std::uint32_t frames = (std::uint32_t) ch.front().size(), nch = (std::uint32_t) ch.size(), bytes = frames * nch * 2;
    const auto u32 = [&] (std::uint32_t v) { f.write ((const char*) &v, 4); };
    const auto u16 = [&] (std::uint16_t v) { f.write ((const char*) &v, 2); };
    f.write ("RIFF", 4); u32 (36 + bytes); f.write ("WAVEfmt ", 8); u32 (16); u16 (1); u16 ((std::uint16_t) nch);
    u32 ((std::uint32_t) rate); u32 ((std::uint32_t) rate * nch * 2); u16 ((std::uint16_t) (nch * 2)); u16 (16);
    f.write ("data", 4); u32 (bytes);
    for (std::uint32_t i = 0; i < frames; ++i)
        for (std::uint32_t c = 0; c < nch; ++c)
            u16 ((std::uint16_t) (std::int16_t) std::lround (std::clamp (ch[c][i], -1.0f, 1.0f) * 32767.0f));
}

struct Loaded
{
    std::shared_ptr<AudioData> audio;
    AnalysisResult analysis;
    std::shared_ptr<const PreparedSource> prepared;
};

// First 30 s of the vocal, analysed once.
Loaded* loaded()
{
    static Loaded l;
    static bool tried = false;
    if (! tried)
    {
        tried = true;
        AudioData full;
        if (vmtest::readWav (vmtest::vocalPath(), full))
        {
            const auto frames = std::min (full.numFrames(), (std::size_t) (30.0 * full.sampleRate));
            for (auto& c : full.channels) c.resize (frames);
            l.audio = std::make_shared<AudioData> (std::move (full));
            l.analysis = analyzeAudio (*l.audio);
            l.prepared = prepareSource (l.audio, l.analysis.pitch);
        }
    }
    return l.audio != nullptr ? &l : nullptr;
}

std::vector<std::vector<float>> render (const Loaded& l, const std::vector<Note>& notes, double end, const char* name)
{
    RenderRequest r;
    r.source = l.prepared.get();
    r.notes = &notes;
    r.endTime = end;
    r.sampleRate = l.audio->sampleRate;
    std::vector<std::vector<float>> out;
    CHECK (renderTrack (r, out));
    if (const char* dir = std::getenv ("VM_E2E_OUT"))
        writeWav (std::string (dir) + "/" + name + ".wav", out, r.sampleRate);
    return out;
}

AnalysisResult reanalyze (const std::vector<std::vector<float>>& out, double rate)
{
    AudioData a;
    a.sampleRate = rate;
    a.channels = out;
    return analyzeAudio (a);
}

// Median over voiced frames of (pitch of b at time warp(t)) - (pitch of a at t), in semitones.
template <typename Warp>
double medianPitchDifference (const PitchTrack& a, const PitchTrack& b, Warp&& warp)
{
    std::vector<double> d;
    for (std::size_t i = 0; i < a.numFrames(); ++i)
    {
        const auto j = (std::size_t) std::llround (warp (double (i) * a.hopSeconds) / b.hopSeconds);
        if (j < b.numFrames() && a.midi[i] > 0.0f && b.midi[j] > 0.0f) d.push_back (double (b.midi[j]) - double (a.midi[i]));
    }
    if (d.size() < 100) return 1.0e9;
    std::nth_element (d.begin(), d.begin() + (long) d.size() / 2, d.end());
    return d[d.size() / 2];
}

double voicedSeconds (const PitchTrack& p)
{
    return double (std::count_if (p.midi.begin(), p.midi.end(), [] (float m) { return m > 0.0f; })) * p.hopSeconds;
}
}

VM_TEST ("e2e: unedited vocal renders identically")
{
    auto* l = loaded();
    if (l == nullptr) { std::printf ("  (skipped, no vocal file)\n"); return; }
    const auto out = render (*l, l->analysis.notes, l->audio->duration(), "identity");
    float worst = 0.0f;
    for (std::size_t i = 0; i < out[0].size() && i < l->audio->numFrames(); ++i)
        worst = std::max (worst, std::abs (out[0][i] - l->audio->channels[0][i]));
    std::printf ("  notes %zu, max abs difference %g\n", l->analysis.notes.size(), double (worst));
    CHECK (worst < 1.0e-4f);
}

VM_TEST ("e2e: shifting every note moves the sung pitch by that amount")
{
    auto* l = loaded();
    if (l == nullptr) return;
    for (float shift : { 3.0f, -4.0f })
    {
        auto notes = l->analysis.notes;
        for (auto& n : notes) n.pitchShift = shift;
        const auto out = render (*l, notes, l->audio->duration(), shift > 0 ? "shift_up3" : "shift_down4");
        const auto re = reanalyze (out, l->audio->sampleRate);
        const double d = medianPitchDifference (*l->analysis.pitch, *re.pitch, [] (double t) { return t; });
        std::printf ("  shift %+.0f st: measured median %+.3f st, voiced %.1f s (source %.1f s)\n", double (shift), d,
                     voicedSeconds (*re.pitch), voicedSeconds (*l->analysis.pitch));
        CHECK_NEAR (d, shift, 0.05);
        CHECK (voicedSeconds (*re.pitch) > 0.9 * voicedSeconds (*l->analysis.pitch));
    }
}

VM_TEST ("e2e: full pitch correction lands notes on semitones with flat curves")
{
    auto* l = loaded();
    if (l == nullptr) return;
    auto notes = l->analysis.notes;
    for (auto& n : notes)
        if (n.kind == NoteKind::Pitched)
        {
            n.pitchShift = std::round (n.detectedPitch) - n.detectedPitch;
            n.pitchModulation = 0.0f;
            n.pitchDrift = 0.0f;
        }
    const auto out = render (*l, notes, l->audio->duration(), "corrected");
    const auto re = reanalyze (out, l->audio->sampleRate);
    const auto offGrid = [] (const PitchTrack& p)
    {
        std::vector<double> d;
        for (float m : p.midi) if (m > 0.0f) d.push_back (std::abs (double (m) - std::round (double (m))) * 100.0);
        std::nth_element (d.begin(), d.begin() + (long) d.size() / 2, d.end());
        return d[d.size() / 2];
    };
    std::printf ("  median distance from the semitone grid: source %.1f cents, corrected %.1f cents\n",
                 offGrid (*l->analysis.pitch), offGrid (*re.pitch));
    CHECK (offGrid (*re.pitch) < 5.0);
}

VM_TEST ("e2e: stretching the whole take keeps pitch and scales duration")
{
    auto* l = loaded();
    if (l == nullptr) return;
    const double ratio = 1.5;
    auto notes = l->analysis.notes;
    // Gaps between notes are not notes, so scale positions around each note start and stretch each note.
    for (auto& n : notes) { n.start *= ratio; n.end *= ratio; }
    const auto out = render (*l, notes, l->audio->duration() * ratio, "stretch_1.5");
    const auto re = reanalyze (out, l->audio->sampleRate);
    const double d = medianPitchDifference (*l->analysis.pitch, *re.pitch, [ratio] (double t) { return t * ratio; });
    std::printf ("  stretch 1.5x: pitch difference %+.3f st, voiced %.1f s (source %.1f s)\n", d,
                 voicedSeconds (*re.pitch), voicedSeconds (*l->analysis.pitch));
    CHECK_NEAR (d, 0.0, 0.05);
    CHECK_NEAR (voicedSeconds (*re.pitch) / voicedSeconds (*l->analysis.pitch), ratio, 0.12);
}
