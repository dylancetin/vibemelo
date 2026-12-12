#include "AnalysisTestHelpers.h"
#include "TestKit.h"
#include <algorithm>
#include <chrono>

using namespace vm;
using vmtest::Synth;

namespace
{
/** Analyses a steady tone and checks the track and the single note against the truth. */
void checkSteadyTone (double midi, double sampleRate, double centsTolerance)
{
    Synth s (1.6, sampleRate);
    s.tone (0.3, 1.0, midi);
    const auto r = analyzeAudio (s.audio());
    const auto& pt = *r.pitch;

    CHECK (pt.hopSeconds > 0.005 && pt.hopSeconds < 0.0061);
    CHECK (pt.midi.size() == pt.voiced.size() && pt.midi.size() == pt.rms.size() && pt.midi.size() == pt.sibilance.size());
    CHECK (pt.numFrames() >= (std::size_t) (1.6 / pt.hopSeconds));

    double worst = 0.0;
    int voiced = 0, expected = 0;
    for (std::size_t i = 0; i < pt.numFrames(); ++i)
    {
        const double t = double (i) * pt.hopSeconds;
        if (t > 0.34 && t < 1.26) // inside the tone, away from its edges
        {
            ++expected;
            if (pt.midi[i] > 0.0f)
            {
                ++voiced;
                worst = std::max (worst, std::abs (double (pt.midi[i]) - midi));
                CHECK (pt.voiced[i] >= 0.5f);
            }
        }
        if (t < 0.25 || t > 1.36)
        {
            CHECK (pt.midi[i] == 0.0f);
            CHECK (pt.voiced[i] < 0.5f);
        }
    }
    CHECK (voiced == expected);
    CHECK_NEAR (worst * 100.0, 0.0, centsTolerance);
    CHECK (vmtest::voicingFlips (pt, 0.0, 1.6) == 2);

    CHECK (r.notes.size() == 1);
    if (r.notes.size() == 1)
    {
        const auto& n = r.notes.front();
        CHECK (n.kind == NoteKind::Pitched);
        CHECK_NEAR (n.detectedPitch, midi, centsTolerance / 100.0);
        CHECK_NEAR (n.srcStart, 0.3, 0.025);
        CHECK_NEAR (n.srcEnd, 1.3, 0.025);
        CHECK (n.srcStart <= 0.3 && n.srcEnd >= 1.3); // nothing of the tone is left outside
        CHECK (n.start == n.srcStart && n.end == n.srcEnd && n.id == 0 && ! n.isEdited());
        CHECK (n.detectedRms > 0.05f && n.detectedPeak > n.detectedRms && n.detectedPeak < 1.0f);
    }
}
}

VM_TEST ("steady tones from low male to high female range are tracked within a few cents")
{
    for (double midi : { 38.0, 43.3, 50.0, 57.5, 64.0, 69.0, 76.25, 81.0, 86.0 })
        checkSteadyTone (midi, 44100.0, 3.0);
}

VM_TEST ("pitch tracking works at other sample rates")
{
    for (double sr : { 16000.0, 22050.0, 48000.0, 96000.0 })
        for (double midi : { 45.0, 62.4, 79.0 })
            checkSteadyTone (midi, sr, 4.0);
}

VM_TEST ("multi-channel input is summed to mono")
{
    Synth s (1.2);
    s.tone (0.1, 1.0, 60.0);
    AudioData stereo;
    stereo.sampleRate = s.sampleRate;
    stereo.channels.push_back (s.samples);
    stereo.channels.push_back (std::vector<float> (s.samples.size(), 0.0f)); // hard left
    const auto r = analyzeAudio (stereo);
    CHECK (r.notes.size() == 1);
    if (! r.notes.empty()) CHECK_NEAR (r.notes.front().detectedPitch, 60.0, 0.03);
}

VM_TEST ("no octave errors on a tone with a weak fundamental or strong even partials")
{
    for (const auto& partials : { std::vector<double> { 0.08, 1.0, 0.6, 0.4, 0.3, 0.2 },   // weak fundamental
                                  std::vector<double> { 1.0, 0.0, 0.5, 0.0, 0.3, 0.0, 0.2 }, // odd partials only
                                  std::vector<double> { 0.5, 1.0, 0.1, 0.7, 0.05, 0.4 } })   // even partials dominate
        for (double midi : { 45.0, 57.0, 69.0 })
        {
            Synth s (1.2);
            s.partials = partials;
            s.tone (0.1, 1.0, midi);
            const auto r = analyzeAudio (s.audio());
            CHECK (r.notes.size() == 1);
            if (! r.notes.empty()) CHECK_NEAR (r.notes.front().detectedPitch, midi, 0.05);
            for (std::size_t i = 0; i < r.pitch->numFrames(); ++i)
            {
                const double t = double (i) * r.pitch->hopSeconds;
                const float m = r.pitch->midi[i];
                if (m > 0.0f) CHECK_NEAR (m, midi, t > 0.13 && t < 1.07 ? 0.03 : 0.6); // the frames straddling the 10 ms fades are less exact
            }
        }
}

VM_TEST ("the pitch track follows vibrato and a noisy tone stays voiced")
{
    Synth s (2.4);
    const auto truth = [] (double t) { return 67.0 + 0.5 * std::sin (2.0 * vmtest::kPi * 6.0 * t); };
    s.tone (0.2, 2.0, truth);
    for (auto& v : s.samples) v += 0.01f * s.noise(); // -30 dB of breath
    const auto r = analyzeAudio (s.audio());
    const auto& pt = *r.pitch;
    double worst = 0.0, lo = 1.0e9, hi = -1.0e9;
    for (std::size_t i = 0; i < pt.numFrames(); ++i)
    {
        const double t = double (i) * pt.hopSeconds;
        if (t < 0.25 || t > 2.15) continue;
        CHECK (pt.midi[i] > 0.0f);
        worst = std::max (worst, std::abs (double (pt.midi[i]) - truth (t - 0.2)));
        lo = std::min (lo, (double) pt.midi[i]);
        hi = std::max (hi, (double) pt.midi[i]);
    }
    CHECK_NEAR (worst, 0.0, 0.08);
    CHECK_NEAR (hi - lo, 1.0, 0.08); // the vibrato depth is not smeared away
    CHECK (vmtest::voicingFlips (pt, 0.0, 2.4) == 2);
}

VM_TEST ("silence, noise and empty input give no pitch")
{
    {
        AudioData empty;
        const auto r = analyzeAudio (empty);
        CHECK (r.pitch != nullptr && r.notes.empty() && ! r.cancelled);
    }
    {
        Synth s (1.0);
        const auto r = analyzeAudio (s.audio());
        CHECK (r.notes.empty());
        CHECK (r.pitch->numFrames() > 150);
        for (float m : r.pitch->midi) CHECK (m == 0.0f);
        for (float v : r.pitch->rms) CHECK (v == 0.0f);
    }
    {
        Synth s (1.5);
        s.noiseBurst (0.2, 1.0, 0.2f);
        const auto r = analyzeAudio (s.audio());
        int voiced = 0;
        float sib = 0.0f;
        for (std::size_t i = 0; i < r.pitch->numFrames(); ++i)
        {
            voiced += r.pitch->midi[i] > 0.0f;
            if (double (i) * r.pitch->hopSeconds > 0.3 && double (i) * r.pitch->hopSeconds < 1.1) sib = std::max (sib, 1.0f - r.pitch->sibilance[i]);
        }
        CHECK (voiced == 0);
        CHECK (sib < 0.2f); // sibilance is high throughout the burst
        CHECK (vmtest::notesOfKind (r, NoteKind::Pitched).empty());
    }
}

VM_TEST ("progress is reported monotonically and analysis can be cancelled")
{
    Synth s (20.0);
    for (int i = 0; i < 40; ++i) s.tone (0.5 * i, 0.45, 55.0 + (i * 7) % 12);

    for (auto algorithm : { Algorithm::Melodic, Algorithm::Percussive, Algorithm::Universal })
    {
        AnalysisOptions options;
        options.algorithm = algorithm;

        float last = -1.0f;
        int calls = 0;
        bool monotonic = true;
        const auto full = analyzeAudio (s.audio(), options, [&] (float p) { monotonic = monotonic && p >= last && p >= 0.0f && p <= 1.0f; last = p; ++calls; return true; });
        CHECK (monotonic);
        CHECK (! full.cancelled && ! full.notes.empty());
        CHECK_NEAR (last, 1.0, 1e-6);
        if (algorithm != Algorithm::Universal) CHECK (calls > 20);

        int budget = 5;
        int after = 0;
        const auto t0 = std::chrono::steady_clock::now();
        const auto r = analyzeAudio (s.audio(), options, [&] (float) { if (budget > 0) { --budget; return true; } ++after; return false; });
        const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        if (algorithm != Algorithm::Universal)
        {
            CHECK (r.cancelled);
            CHECK (r.notes.empty());
            CHECK (after == 1); // stops at the first refusal
            CHECK (seconds < 0.5);
        }
        CHECK (r.pitch != nullptr);
    }
}

VM_TEST ("melodic analysis runs much faster than 20x realtime")
{
    Synth s (30.0);
    for (int i = 0; i < 75; ++i) s.tone (0.4 * i, 0.38, [i] (double t) { return 50.0 + (i * 5) % 19 + 0.3 * std::sin (2.0 * vmtest::kPi * 5.5 * t); });
    const auto audio = s.audio();
    const auto t0 = std::chrono::steady_clock::now();
    const auto r = analyzeAudio (audio);
    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    std::printf ("  30 s analysed in %.3f s = %.0fx realtime\n", seconds, 30.0 / seconds);
    CHECK (30.0 / seconds > 20.0);
    CHECK (vmtest::notesOfKind (r, NoteKind::Pitched).size() == 75);
}
