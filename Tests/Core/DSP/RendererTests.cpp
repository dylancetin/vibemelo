#include "DspTestUtil.h"
#include "TestKit.h"
#include <chrono>
#include <limits>

using namespace vm;
using namespace dsptest;

namespace
{
constexpr double fs = 44100.0;

// One steady note at A3 (220 Hz) from 0.3 s to 1.3 s.
Fixture singleNote (double vibDepth = 0.0, double midi = 57.0)
{
    Scene sc;
    sc.dur = 1.6;
    sc.parts = { voiced (0.3, 1.3, midi, vibDepth) };
    auto f = makeFixture (sc);
    f.notes = { makeNote (1, 0.3, 1.3, float (midi)) };
    return f;
}

// A short phrase: breath, a note with vibrato, a consonant, two legato notes, a consonant, a last note.
Scene phraseScene()
{
    Scene sc;
    sc.dur = 4.0;
    sc.parts = { burst (0.10, 0.22), voiced (0.30, 1.00, 57.0, 0.35), burst (1.05, 1.13), voiced (1.20, 1.90, 60.0),
                 voiced (1.90, 2.60, 62.0, 0.2), burst (2.68, 2.76), voiced (2.85, 3.60, 64.0, 0.3) };
    sc.parts[4].attack = 0.005;
    sc.parts[3].release = 0.005;
    return sc;
}

Fixture phrase()
{
    auto f = makeFixture (phraseScene());
    f.notes = { makeNote (1, 0.10, 0.22, 0.0f, NoteKind::Sibilant), makeNote (2, 0.30, 1.00, 57.0f),
                makeNote (3, 1.05, 1.13, 0.0f, NoteKind::Sibilant), makeNote (4, 1.20, 1.90, 60.0f),
                makeNote (5, 1.90, 2.60, 62.0f), makeNote (6, 2.68, 2.76, 0.0f, NoteKind::Noise), makeNote (7, 2.85, 3.60, 64.0f) };
    return f;
}

double seconds (std::chrono::steady_clock::time_point since)
{
    return std::chrono::duration<double> (std::chrono::steady_clock::now() - since).count();
}
} // namespace

VM_TEST ("unedited notes reproduce the source exactly")
{
    auto f = phrase();
    const auto out = f.render (0.0, 4.0);
    CHECK (out.size() == 1);
    CHECK (maxDiff (out[0], f.src()) == 0.0);

    // no notes at all: the source plays in place; a track offset moves it
    f.notes.clear();
    const auto plain = f.render (0.0, 4.0);
    CHECK (maxDiff (plain[0], f.src()) == 0.0);
    const auto moved = f.render (1.0, 3.0, 0.0, 1.0);
    CHECK (moved[0].size() == 88200);
    CHECK (std::equal (moved[0].begin(), moved[0].end(), f.src().begin()));
}

VM_TEST ("pitch shifts land on the target pitch and keep the formants")
{
    std::printf ("    shift   pitch error   formant est   envelope error   HNR      (reference HNR)\n");
    for (const float shift : { -7.0f, -3.0f, -1.0f, 1.0f, 3.0f, 7.0f })
    {
        auto f = singleNote();
        f.notes[0].pitchShift = shift;
        const auto out = f.render (0.0, 1.6)[0];
        const double target = midiToHz (57.0 + shift);
        const double hz = pitchAt (out, fs, 0.8, target);
        CHECK_NEAR (cents (hz, target), 0.0, 10.0);

        const auto h = analyseHarmonics (out, fs, 0.6, 1.0, target);
        const double formant = estimateFormantShift (h);
        CHECK_NEAR (formant, 0.0, 0.6);
        // level: power is kept
        CHECK_NEAR (rmsOf (out, fs, 0.6, 1.0) / rmsOf (f.src(), fs, 0.6, 1.0), 1.0, 0.25);

        // quality numbers against a signal synthesised directly at the target pitch
        Scene ref;
        ref.dur = 1.6;
        ref.parts = { voiced (0.3, 1.3, 57.0 + shift) };
        const auto refH = analyseHarmonics (renderScene (ref), fs, 0.6, 1.0, target);
        std::printf ("    %+5.1f   %+6.2f cents  %+5.1f st      %5.2f dB         %5.1f dB (%5.1f dB)\n", double (shift), cents (hz, target),
                     formant, envelopeErrorDb (h, 0.0), h.hnrDb, refH.hnrDb);
        CHECK (h.hnrDb > 20.0);
        CHECK (envelopeErrorDb (h, 0.0) < 4.0);
        CHECK (maxJump (out) < 1.5 * maxJump (f.src()) * std::max (1.0, std::pow (2.0, shift / 12.0)));
    }
}

VM_TEST ("shifted vibrato voice is close to one synthesised at the target pitch")
{
    // A note with vibrato and a slow rise, shifted, against the same note synthesised directly at the
    // shifted pitch. Unlike a steady tone, grains from different periods differ here, so this shows how
    // clean the overlap-add is. The floor of the measure: the reference against itself 2 ms later.
    const auto scene = [] (double shift)
    {
        Scene sc;
        sc.dur = 1.6;
        Part p;
        p.t0 = 0.3;
        p.t1 = 1.3;
        p.midi = [shift] (double t) { return 57.0 + shift + 0.4 * (t - 0.8) + 0.5 * std::sin (2.0 * pi * 5.5 * (t - 0.3)); };
        sc.parts = { p };
        return sc;
    };
    auto f = makeFixture (scene (0.0));
    f.notes = { makeNote (1, 0.3, 1.3, 57.0f) };
    std::printf ("    shift   log-spectral distance (0..5 kHz)   floor   level vs reference\n");
    for (const float shift : { -7.0f, -3.0f, 3.0f, 7.0f })
    {
        f.notes[0].pitchShift = shift;
        const auto out = f.render (0.0, 1.6)[0];
        const auto ref = renderScene (scene (shift));
        std::vector<float> later (ref.size(), 0.0f);
        std::copy (ref.begin(), ref.end() - 88, later.begin() + 88);
        const double lsd = logSpectralDistance (out, ref, fs, 0.4, 1.2), floorLsd = logSpectralDistance (later, ref, fs, 0.4, 1.2);
        const double level = 20.0 * std::log10 (rmsOf (out, fs, 0.4, 1.2) / rmsOf (ref, fs, 0.4, 1.2));
        std::printf ("    %+5.1f   %5.2f dB                              %4.2f dB  %+.2f dB\n", double (shift), lsd, floorLsd, level);
        CHECK (lsd < 6.0);
        // (the renderer keeps the level of the source; the reference's own level depends on its pitch)
        CHECK (std::abs (level) < 4.0);
    }
}

VM_TEST ("formant shift moves the envelope and leaves the pitch")
{
    for (const float shift : { -4.0f, 3.0f })
    {
        auto f = singleNote();
        f.notes[0].formantShift = shift;
        const auto out = f.render (0.0, 1.6)[0];
        const double hz = pitchAt (out, fs, 0.8, 220.0);
        CHECK_NEAR (cents (hz, 220.0), 0.0, 5.0);
        const auto h = analyseHarmonics (out, fs, 0.6, 1.0, 220.0);
        const double formant = estimateFormantShift (h);
        std::printf ("    formantShift %+.0f: measured %+.1f st, pitch %+.2f cents, HNR %.1f dB\n", double (shift), formant, cents (hz, 220.0), h.hnrDb);
        CHECK_NEAR (formant, shift, 0.8);
        CHECK_NEAR (rmsOf (out, fs, 0.6, 1.0) / rmsOf (f.src(), fs, 0.6, 1.0), 1.0, 0.35);
    }
    // together with a pitch shift
    auto f = singleNote();
    f.notes[0].formantShift = 2.0f;
    f.notes[0].pitchShift = -3.0f;
    const auto out = f.render (0.0, 1.6)[0];
    const double target = midiToHz (54.0);
    CHECK_NEAR (cents (pitchAt (out, fs, 0.8, target), target), 0.0, 10.0);
    CHECK_NEAR (estimateFormantShift (analyseHarmonics (out, fs, 0.6, 1.0, target)), 2.0, 0.8);
}

VM_TEST ("pitch modulation and drift scale the vibrato")
{
    auto f = singleNote (0.5);
    const auto spread = [&] (const std::vector<float>& x, double centreHz)
    {
        double lo = 1.0e9, hi = -1.0e9;
        for (double t = 0.5; t <= 1.1; t += 0.01)
        {
            const double c = cents (pitchAt (x, fs, t, centreHz, 0.04), centreHz);
            lo = std::min (lo, c);
            hi = std::max (hi, c);
        }
        return hi - lo;
    };
    const double before = spread (f.src(), 220.0);
    CHECK (before > 80.0); // +-50 cents of vibrato, measured over 40 ms windows

    f.notes[0].pitchModulation = 0.0f;
    const auto flat = f.render (0.0, 1.6)[0];
    const double after = spread (flat, 220.0);
    std::printf ("    vibrato peak-to-peak: %.1f cents -> %.1f cents\n", before, after);
    CHECK (after < 12.0);

    f.notes[0].pitchModulation = 2.0f;
    const auto wide = f.render (0.0, 1.6)[0];
    CHECK_NEAR (spread (wide, 220.0) / before, 2.0, 0.3);

    // the edit is combined with a shift
    f.notes[0].pitchModulation = 0.0f;
    f.notes[0].pitchShift = 2.0f;
    const auto both = f.render (0.0, 1.6)[0];
    CHECK (spread (both, midiToHz (59.0)) < 12.0);
    CHECK_NEAR (cents (pitchAt (both, fs, 0.8, midiToHz (59.0)), midiToHz (59.0)), 0.0, 10.0);
}

VM_TEST ("stretching changes the duration and not the pitch")
{
    for (const double ratio : { 0.5, 1.5, 2.0 })
    {
        auto f = singleNote();
        f.notes[0].end = 0.3 + ratio;
        const double dur = 0.6 + ratio;
        const auto out = f.render (0.0, dur)[0];
        CHECK (out.size() == (std::size_t) std::llround (dur * fs));

        // where the level crosses half of the sustained level
        const double level = rmsOf (out, fs, 0.3 + 0.3 * ratio, 0.3 + 0.7 * ratio);
        CHECK_NEAR (level / rmsOf (f.src(), fs, 0.6, 1.0), 1.0, 0.1);
        double first = -1.0, last = -1.0;
        for (double t = 0.0; t + 0.01 <= dur; t += 0.002)
            if (rmsOf (out, fs, t, t + 0.01) > 0.5 * level)
            {
                if (first < 0.0) first = t + 0.005;
                last = t + 0.005;
            }
        // (the source's 20 ms release is stretched too, the attack is kept as it is)
        CHECK_NEAR (first, 0.31, 0.01);
        CHECK_NEAR (last, 0.3 + ratio - 0.01 * ratio, 0.012);

        const double hz = pitchAt (out, fs, 0.3 + 0.5 * ratio, 220.0);
        const auto h = analyseHarmonics (out, fs, 0.3 + 0.3 * ratio, 0.3 + 0.7 * ratio, 220.0);
        std::printf ("    x%.1f: sounding %.3f .. %.3f s, pitch %+.2f cents, HNR %.1f dB, formant est %+.1f st\n", ratio, first, last,
                     cents (hz, 220.0), h.hnrDb, estimateFormantShift (h));
        CHECK_NEAR (cents (hz, 220.0), 0.0, 5.0);
        CHECK (h.hnrDb > 25.0);
        CHECK_NEAR (estimateFormantShift (h), 0.0, 0.5);
        CHECK (rmsOf (out, fs, 0.35 + ratio, dur) < 1.0e-3 * level);
        CHECK (maxJump (out) < 1.3 * maxJump (f.src()));
    }
}

VM_TEST ("stretching noise keeps its level and its onset")
{
    Scene sc;
    sc.dur = 1.2;
    sc.parts = { burst (0.3, 0.6, 0.2) };
    auto f = makeFixture (sc);
    f.notes = { makeNote (1, 0.3, 0.6, 0.0f, NoteKind::Sibilant) };
    f.notes[0].pitchShift = 5.0f; // ignored for unpitched notes
    const auto same = f.render (0.0, 1.2)[0];
    CHECK (maxDiff (same, f.src()) == 0.0);

    f.notes[0].end = 0.9; // x2
    const auto out = f.render (0.0, 1.2)[0];
    CHECK_NEAR (rmsOf (out, fs, 0.4, 0.8) / rmsOf (f.src(), fs, 0.35, 0.55), 1.0, 0.15);
    CHECK (rmsOf (out, fs, 0.95, 1.2) < 1.0e-4);
    // the onset is not stretched: the first 10 ms are the source's
    CHECK_NEAR (rmsOf (out, fs, 0.3, 0.31) / rmsOf (f.src(), fs, 0.3, 0.31), 1.0, 0.15);
    // no pumping at the grain rate: short-time level is as even as the source's
    const auto flutter = [&] (const std::vector<float>& x, double t0, double t1)
    {
        double lo = 1.0e9, hi = 0.0;
        for (double t = t0; t + 0.02 <= t1; t += 0.01)
        {
            const double r = rmsOf (x, fs, t, t + 0.02);
            lo = std::min (lo, r);
            hi = std::max (hi, r);
        }
        return hi / lo;
    };
    std::printf ("    20 ms level spread: source %.2f, stretched x2 %.2f\n", flutter (f.src(), 0.32, 0.58), flutter (out, 0.34, 0.86));
    CHECK (flutter (out, 0.34, 0.86) < 1.5 * flutter (f.src(), 0.32, 0.58));
}

VM_TEST ("time handles warp inside a note")
{
    // 220 Hz for the first half of the note, 277 Hz for the second; the handle moves the change from 0.8 s to 0.6 s
    Scene sc;
    sc.dur = 1.6;
    Part p;
    p.t0 = 0.3;
    p.t1 = 1.3;
    p.midi = [] (double t) { return t < 0.8 ? 57.0 : 61.0; };
    sc.parts = { p };
    auto f = makeFixture (sc);
    f.notes = { makeNote (1, 0.3, 1.3, 59.0f) };
    f.notes[0].timeHandles.push_back ({ 0.8, 0.6 });
    const auto out = f.render (0.0, 1.6)[0];
    const double lowHz = midiToHz (57.0), highHz = midiToHz (61.0);
    CHECK_NEAR (cents (pitchAt (out, fs, 0.5, lowHz, 0.06), lowHz), 0.0, 10.0);
    CHECK_NEAR (cents (pitchAt (out, fs, 0.7, highHz, 0.06), highHz), 0.0, 10.0);
    CHECK_NEAR (cents (pitchAt (out, fs, 1.2, highHz, 0.06), highHz), 0.0, 10.0);
    // ends stay where they were
    CHECK (rmsOf (out, fs, 0.0, 0.29) < 1.0e-4);
    CHECK (rmsOf (out, fs, 1.31, 1.6) < 1.0e-4);
    CHECK_NEAR (rmsOf (out, fs, 0.35, 1.25) / rmsOf (f.src(), fs, 0.35, 1.25), 1.0, 0.1);
}

VM_TEST ("moving a note leaves nothing behind and gaps follow the rule")
{
    Scene sc;
    sc.dur = 3.0;
    // a breath that is not part of any note, a note, and some material at the place the note is moved to
    sc.parts = { burst (0.1, 0.2), voiced (0.5, 1.0, 57.0), burst (2.1, 2.2), voiced (2.6, 2.9, 64.0) };
    auto f = makeFixture (sc);
    f.notes = { makeNote (1, 0.5, 1.0, 57.0f), makeNote (2, 2.6, 2.9, 64.0f) };
    f.notes[0].start = 2.0;
    f.notes[0].end = 2.5;
    const auto out = f.render (0.0, 3.0)[0];
    const auto& src = f.src();

    CHECK (rmsOf (out, fs, 0.5, 1.0) == 0.0);                                 // old place is silent
    CHECK (std::equal (out.begin(), out.begin() + 17640, src.begin()));       // uncovered source before it plays in place
    CHECK_NEAR (rmsOf (out, fs, 2.05, 2.45) / rmsOf (src, fs, 0.55, 0.95), 1.0, 0.03); // the note sounds at the new place
    CHECK_NEAR (cents (pitchAt (out, fs, 2.25, 220.0), 220.0), 0.0, 3.0);
    // the source material under the moved note is covered by it, not mixed in
    CHECK (analyseHarmonics (out, fs, 2.08, 2.22, 220.0).hnrDb > 25.0);
    // the untouched note after it is the source
    CHECK (std::equal (out.begin() + 112000, out.end(), src.begin() + 112000));
    // moved audio is the source audio, displaced by 1.5 s
    double err = 0.0, ref = 0.0;
    for (std::size_t i = 24000; i < 42000; ++i)
    {
        err += std::pow (double (out[i + 66150]) - src[i], 2.0);
        ref += std::pow (double (src[i]), 2.0);
    }
    std::printf ("    moved note vs source: %.1f dB\n", 10.0 * std::log10 (err / ref));
    CHECK (err < 1.0e-3 * ref);

    // a note stretched shorter leaves silence in the rest of its old slot
    f.notes[0].start = 0.5;
    f.notes[0].end = 0.8;
    const auto shorter = f.render (0.0, 3.0)[0];
    CHECK (rmsOf (shorter, fs, 0.805, 1.0) == 0.0);
    CHECK (rmsOf (shorter, fs, 0.55, 0.75) > 0.5 * rmsOf (src, fs, 0.55, 0.95));
    CHECK (rmsOf (shorter, fs, 2.1, 2.2) > 0.5 * rmsOf (src, fs, 2.1, 2.2)); // and the burst at 2.1 s is back
}

VM_TEST ("gain, fades, mute and attack")
{
    auto f = phrase();
    const auto& src = f.src();
    f.notes[1].gainDb = -6.0f;
    f.notes[3].muted = true;
    f.notes[6].fadeIn = 0.3f;
    f.notes[6].fadeOut = 0.2f;
    const auto out = f.render (0.0, 4.0)[0];
    CHECK_NEAR (rmsOf (out, fs, 0.4, 0.9) / rmsOf (src, fs, 0.4, 0.9), std::pow (10.0, -6.0 / 20.0), 1.0e-4);
    CHECK (rmsOf (out, fs, 1.21, 1.89) == 0.0);
    CHECK (std::equal (out.begin() + 88200, out.begin() + 110000, src.begin() + 88200)); // the neighbour is untouched
    CHECK (rmsOf (out, fs, 2.86, 2.90) < 0.1 * rmsOf (src, fs, 2.86, 2.90));
    CHECK_NEAR (rmsOf (out, fs, 2.99, 3.01) / rmsOf (src, fs, 2.99, 3.01), 0.5, 0.05);
    CHECK_NEAR (rmsOf (out, fs, 3.2, 3.35) / rmsOf (src, fs, 3.2, 3.35), 1.0, 1.0e-6);
    CHECK (rmsOf (out, fs, 3.55, 3.60) < 0.2 * rmsOf (src, fs, 3.55, 3.60));
    CHECK (maxJump (out) < 1.2 * maxJump (src));

    // gain applies to resynthesised notes as well
    f.notes[1].pitchShift = 2.0f;
    const auto shifted = f.render (0.0, 4.0)[0];
    CHECK_NEAR (rmsOf (shifted, fs, 0.4, 0.9) / rmsOf (src, fs, 0.4, 0.9), std::pow (10.0, -6.0 / 20.0), 0.08);

    // attack: a note that swells in over 150 ms
    Scene sc;
    sc.dur = 1.6;
    sc.parts = { voiced (0.3, 1.3, 57.0) };
    sc.parts[0].attack = 0.15;
    auto g = makeFixture (sc);
    g.notes = { makeNote (1, 0.3, 1.3, 57.0f) };
    const double early = rmsOf (g.src(), fs, 0.32, 0.36);
    g.notes[0].attackSpeed = 1.0f;
    const auto hard = g.render (0.0, 1.6)[0];
    g.notes[0].attackSpeed = -1.0f;
    const auto soft = g.render (0.0, 1.6)[0];
    std::printf ("    level 20..60 ms into the note: soft %.4f, as sung %.4f, hard %.4f\n", rmsOf (soft, fs, 0.32, 0.36), early, rmsOf (hard, fs, 0.32, 0.36));
    CHECK (rmsOf (hard, fs, 0.32, 0.36) > 1.5 * early);
    CHECK (rmsOf (soft, fs, 0.32, 0.36) < 0.67 * early);
    CHECK_NEAR (rmsOf (hard, fs, 0.7, 1.2) / rmsOf (g.src(), fs, 0.7, 1.2), 1.0, 1.0e-6);
    CHECK_NEAR (rmsOf (soft, fs, 0.7, 1.2) / rmsOf (g.src(), fs, 0.7, 1.2), 1.0, 1.0e-6);
    CHECK (maxJump (hard) < 1.2 * maxJump (g.src()));
}

namespace
{
// The phrase with every kind of edit on it.
Fixture editedPhrase()
{
    auto f = phrase();
    f.notes[0].gainDb = 3.0f;
    f.notes[1].pitchShift = 2.0f;
    f.notes[1].pitchModulation = 0.3f;
    f.notes[1].attackSpeed = 0.5f;
    f.notes[2].start = 1.02; // consonant moved earlier and stretched
    f.notes[2].end = 1.14;
    f.notes[3].pitchShift = -1.0f;
    f.notes[3].formantShift = 1.5f;
    f.notes[4].pitchShift = 3.0f;
    f.notes[4].pitchDrift = 0.0f;
    f.notes[4].fadeOut = 0.1f;
    f.notes[6].start = 2.9; // last note later and longer, with a handle
    f.notes[6].end = 3.95;
    f.notes[6].timeHandles.push_back ({ 3.1, 3.3 });
    f.notes[6].pitchShift = -2.0f;
    return f;
}
} // namespace

VM_TEST ("rendering in chunks equals rendering at once")
{
    auto f = editedPhrase();
    // stereo, so both channels are covered
    f.audio->channels.push_back (f.audio->channels[0]);
    for (auto& v : f.audio->channels[1]) v *= 0.5f;
    f.prepare();

    for (const double rate : { 44100.0, 48000.0 })
    {
        const double offset = rate == 44100.0 ? 0.0 : 0.25;
        for (auto& n : f.notes)
        {
            n.start += offset;
            n.end += offset;
            for (auto& h : n.timeHandles) h.dstTime += offset;
        }
        const auto whole = f.render (0.0, 4.2, rate, offset);
        const auto total = (long long) std::llround (4.2 * rate);
        CHECK ((long long) whole[0].size() == total);

        std::vector<std::vector<float>> joined (2);
        std::uint32_t rng = 7;
        long long pos = 0;
        while (pos < total)
        {
            rng = rng * 1664525u + 1013904223u;
            const long long len = std::min<long long> (total - pos, 1 + (rng >> 8) % (pos % 3 == 0 ? 9000 : 300));
            const auto part = f.render (double (pos) / rate, double (pos + len) / rate, rate, offset);
            CHECK ((long long) part[0].size() == len);
            for (std::size_t ch = 0; ch < 2; ++ch) joined[ch].insert (joined[ch].end(), part[ch].begin(), part[ch].end());
            pos += len;
        }
        CHECK (maxDiff (joined[0], whole[0]) == 0.0);
        CHECK (maxDiff (joined[1], whole[1]) == 0.0);
        CHECK (rmsOf (whole[0], rate, 0.5, 3.5) > 0.01);
        CHECK (maxJump (whole[0]) < 2.0 * maxJump (f.src()));
    }
}

VM_TEST ("stereo keeps its image")
{
    auto f = editedPhrase();
    auto right = f.audio->channels[0];
    for (auto& v : right) v *= -0.4f;
    f.audio->channels.push_back (right);
    f.prepare();
    const auto out = f.render (0.0, 4.2);
    CHECK (out.size() == 2);
    double worst = 0.0;
    for (std::size_t i = 0; i < out[0].size(); ++i) worst = std::max (worst, (double) std::abs (out[1][i] + 0.4f * out[0][i]));
    CHECK (worst < 1.0e-5);
}

VM_TEST ("adjacent notes with different shifts join without a step")
{
    auto f = phrase();
    f.notes[4].pitchShift = 3.0f; // second of the two legato notes
    const auto out = f.render (0.0, 4.0)[0];
    const auto& src = f.src();
    CHECK (std::equal (out.begin(), out.begin() + 83000, src.begin())); // the unedited neighbour is untouched up to the join
    const double up3 = std::pow (2.0, 3.0 / 12.0), down2 = std::pow (2.0, -2.0 / 12.0);
    const double src23 = pitchAt (src, fs, 2.3, midiToHz (62.0)), src16 = pitchAt (src, fs, 1.6, midiToHz (60.0));
    CHECK_NEAR (cents (pitchAt (out, fs, 2.3, src23 * up3), src23 * up3), 0.0, 10.0);
    CHECK (maxJump (out, 80000, 90000) < 1.5 * maxJump (src, 80000, 90000));
    // level stays even through the join (no dip from phase cancellation in the crossfade)
    const auto lowest = [&] (const std::vector<float>& x)
    {
        double lo = 1.0e9;
        for (double t = 1.85; t < 1.99; t += 0.002) lo = std::min (lo, rmsOf (x, fs, t, t + 0.01));
        return lo;
    };
    std::printf ("    lowest 10 ms level around the join: source %.3f, one note shifted %.3f", lowest (src), lowest (out));
    CHECK (lowest (out) > 0.8 * lowest (src));

    // both edited: one chain, the shift glides between them
    f.notes[3].pitchShift = -2.0f;
    const auto both = f.render (0.0, 4.0)[0];
    CHECK_NEAR (cents (pitchAt (both, fs, 1.6, src16 * down2), src16 * down2), 0.0, 10.0);
    CHECK_NEAR (cents (pitchAt (both, fs, 2.3, src23 * up3), src23 * up3), 0.0, 10.0);
    CHECK (maxJump (both, 80000, 90000) < 1.5 * maxJump (src, 80000, 90000));
    std::printf (", both shifted %.3f\n", lowest (both));
    CHECK (lowest (both) > 0.6 * lowest (src)); // (the source itself dips to nothing for 10 ms here)
}

VM_TEST ("a corrupted pitch track does not cause clicks or dropouts")
{
    auto f = phrase();
    std::uint32_t rng = 99;
    const auto rnd = [&rng] { rng = rng * 1664525u + 1013904223u; return double (rng >> 8) / 16777216.0; };
    auto& pt = *f.pitch;
    for (std::size_t i = 0; i < pt.midi.size(); ++i)
    {
        const double r = rnd();
        if (pt.midi[i] > 0.0f)
        {
            if (r < 0.06) pt.midi[i] += 12.0f;                         // octave errors
            else if (r < 0.12) pt.midi[i] -= 12.0f;
            else if (r < 0.22) { pt.midi[i] = 0.0f; pt.voiced[i] = 0.0f; } // dropouts
            else if (r < 0.27) pt.midi[i] += float (rnd() * 6.0 - 3.0);  // nonsense
        }
        else if (r < 0.15)
        {
            pt.midi[i] = float (50.0 + rnd() * 20.0); // unvoiced frames called voiced
            pt.voiced[i] = 1.0f;
        }
    }
    // pitch missing at note edges
    for (const auto& n : f.notes)
        for (std::size_t i = 0; i < pt.midi.size(); ++i)
        {
            const double t = double (i) * pt.hopSeconds;
            if (std::abs (t - n.srcStart) < 0.03 || std::abs (t - n.srcEnd) < 0.03) pt.midi[i] = 0.0f;
        }
    f.prepare();
    const auto& src = f.src();

    for (auto& n : f.notes)
        if (n.kind == NoteKind::Pitched) n.pitchShift = 3.0f;
    f.notes[6].end = 3.9; // and a stretch
    const auto out = f.render (0.0, 4.0)[0];
    bool finite = true;
    for (float v : out) finite = finite && std::isfinite (v);
    CHECK (finite);
    std::printf ("    largest sample step: source %.3f, render %.3f\n", maxJump (src), maxJump (out));
    CHECK (maxJump (out) < 2.0 * maxJump (src));
    // no dropouts: every note still sounds throughout, at about its level
    for (const auto& n : f.notes)
        if (n.kind == NoteKind::Pitched)
            for (double t = n.start + 0.05; t + 0.03 < n.end - 0.05; t += 0.01)
                CHECK (rmsOf (out, fs, t, t + 0.03) > 0.5 * rmsOf (src, fs, 0.5, 0.9));
    // and the shift still lands, measured where the track was good enough to be believed
    const double target = midiToHz (63.0);
    CHECK_NEAR (cents (pitchAt (out, fs, 1.55, target), target), 0.0, 15.0);
}

VM_TEST ("output at another sample rate")
{
    // a plain sine survives the conversion
    Fixture f;
    f.audio->sampleRate = 44100.0;
    f.audio->channels.emplace_back (44100);
    for (std::size_t i = 0; i < 44100; ++i) f.audio->channels[0][i] = float (0.5 * std::sin (2.0 * pi * 1000.0 * double (i) / 44100.0));
    f.prepare();
    for (const double rate : { 48000.0, 22050.0, 96000.0 })
    {
        const auto out = f.render (0.0, 1.0, rate)[0];
        CHECK (out.size() == (std::size_t) rate);
        double worst = 0.0;
        for (std::size_t i = (std::size_t) (0.1 * rate); i < (std::size_t) (0.9 * rate); ++i)
            worst = std::max (worst, std::abs (double (out[i]) - 0.5 * std::sin (2.0 * pi * 1000.0 * double (i) / rate)));
        CHECK (worst < 1.0e-3);
    }

    auto g = singleNote();
    g.notes[0].pitchShift = 3.0f;
    const auto out = g.render (0.0, 1.6, 48000.0)[0];
    CHECK (out.size() == 76800);
    const double target = midiToHz (60.0);
    CHECK_NEAR (cents (pitchAt (out, 48000.0, 0.8, target), target), 0.0, 10.0);
    CHECK_NEAR (rmsOf (out, 48000.0, 0.6, 1.0) / rmsOf (g.render (0.0, 1.6)[0], fs, 0.6, 1.0), 1.0, 0.01);
}

VM_TEST ("cancellation and degenerate input")
{
    auto f = editedPhrase();
    RenderRequest r;
    r.source = f.prepared.get();
    r.notes = &f.notes;
    r.startTime = 0.0;
    r.endTime = 4.0;
    std::vector<std::vector<float>> out;
    CHECK (! renderTrack (r, out, [] { return true; }));
    int polls = 0;
    CHECK (! renderTrack (r, out, [&polls] { return ++polls > 3; }));
    polls = 0;
    CHECK (renderTrack (r, out, [&polls] { ++polls; return false; }));
    CHECK (polls > 8); // polled regularly over 4 s of audio

    // empty range, no notes pointer, empty audio, zero-length and overlapping notes
    r.endTime = 0.0;
    CHECK (renderTrack (r, out));
    CHECK (out.size() == 1 && out[0].empty());
    r.endTime = 1.0;
    r.notes = nullptr;
    CHECK (renderTrack (r, out));
    CHECK (maxDiff (out[0], std::vector<float> (f.src().begin(), f.src().begin() + 44100)) == 0.0);

    auto empty = prepareSource (std::make_shared<AudioData>(), nullptr);
    r.source = empty.get();
    CHECK (renderTrack (r, out));
    CHECK (out.empty());

    auto bad = editedPhrase();
    bad.notes[1].end = bad.notes[1].start; // zero length
    bad.notes[4].start = 1.5;              // overlaps the previous note
    bad.notes.push_back (makeNote (99, 7.0, 9.0, 60.0f)); // beyond the audio
    bad.notes.back().pitchShift = 1.0f;
    const auto rendered = bad.render (0.0, 10.0)[0];
    bool finite = true;
    for (float v : rendered) finite = finite && std::isfinite (v);
    CHECK (finite);
    CHECK (rmsOf (rendered, fs, 7.0, 9.0) == 0.0);

    // a source without a pitch track still stretches
    auto plain = phrase();
    plain.pitch.reset();
    plain.prepare();
    plain.notes[3].end = 2.2;
    plain.notes[4].start = 2.2;
    plain.notes[4].end = 2.9;
    plain.notes[5].start = 2.98;
    plain.notes[5].end = 3.06;
    plain.notes[6].start = 3.15;
    plain.notes[6].end = 3.9;
    const auto stretched = plain.render (0.0, 4.0)[0];
    CHECK_NEAR (rmsOf (stretched, fs, 1.3, 2.1) / rmsOf (plain.src(), fs, 1.3, 1.8), 1.0, 0.15);
    CHECK_NEAR (cents (pitchAt (stretched, fs, 1.7, midiToHz (60.0)), midiToHz (60.0)), 0.0, 10.0);
}

VM_TEST ("speed")
{
    // 30 s of stereo at 44.1 kHz: the phrase repeated, every note edited
    const auto one = renderScene (phraseScene());
    const int repeats = 8;
    Fixture f;
    f.audio->sampleRate = fs;
    f.audio->channels.resize (2);
    const auto onePitch = trackOf (phraseScene(), one);
    for (int r = 0; r < repeats; ++r)
    {
        f.audio->channels[0].insert (f.audio->channels[0].end(), one.begin(), one.end());
        for (float v : one) f.audio->channels[1].push_back (0.7f * v);
        const std::size_t frames = 800; // 4 s at 5 ms
        f.pitch->midi.insert (f.pitch->midi.end(), onePitch.midi.begin(), onePitch.midi.begin() + frames);
        f.pitch->voiced.insert (f.pitch->voiced.end(), onePitch.voiced.begin(), onePitch.voiced.begin() + frames);
        f.pitch->rms.insert (f.pitch->rms.end(), onePitch.rms.begin(), onePitch.rms.begin() + frames);
        f.pitch->sibilance.insert (f.pitch->sibilance.end(), onePitch.sibilance.begin(), onePitch.sibilance.begin() + frames);
        auto notes = editedPhrase().notes;
        for (auto& n : notes)
        {
            n.id += (NoteId) (100 * r);
            n.srcStart += 4.0 * r;
            n.srcEnd += 4.0 * r;
            n.start += 4.0 * r;
            n.end += 4.0 * r;
            for (auto& h : n.timeHandles) { h.srcTime += 4.0 * r; h.dstTime += 4.0 * r; }
            f.notes.push_back (n);
        }
    }
    f.pitch->hopSeconds = 0.005;
    const double dur = 4.0 * repeats;

    auto t0 = std::chrono::steady_clock::now();
    f.prepare();
    const double prepareTime = seconds (t0);

    t0 = std::chrono::steady_clock::now();
    const auto out = f.render (0.0, dur);
    const double renderTime = seconds (t0);

    // the way the engine uses it: many small ranges
    t0 = std::chrono::steady_clock::now();
    for (double t = 0.0; t < dur; t += 0.1) f.render (t, t + 0.1);
    const double chunkedTime = seconds (t0);

    t0 = std::chrono::steady_clock::now();
    f.render (0.0, dur, 48000.0);
    const double resampledTime = seconds (t0);

    for (auto& n : f.notes) n = makeNote (n.id, n.srcStart, n.srcEnd, n.detectedPitch, n.kind);
    t0 = std::chrono::steady_clock::now();
    f.render (0.0, dur);
    const double plainTime = seconds (t0);

    std::printf ("    %.0f s stereo 44.1 kHz: prepareSource %.0fx realtime, render (all notes edited) %.0fx, in 100 ms ranges %.0fx,\n"
                 "    at 48 kHz output %.0fx, unedited %.0fx\n",
                 dur, dur / prepareTime, dur / renderTime, dur / chunkedTime, dur / resampledTime, dur / plainTime);
    CHECK (dur / prepareTime > 30.0);
    CHECK (dur / renderTime > 10.0);
    CHECK (dur / chunkedTime > 10.0);
    CHECK (out[0].size() == (std::size_t) std::llround (dur * fs));
}

VM_TEST ("deleted audio stays silent in place")
{
    Scene sc;
    sc.dur = 3.0;
    sc.parts = { voiced (0.5, 1.0, 57.0), voiced (1.5, 2.0, 60.0), voiced (2.4, 2.8, 64.0) };
    auto f = makeFixture (sc);
    f.notes = { makeNote (1, 0.5, 1.0, 57.0f), makeNote (3, 2.4, 2.8, 64.0f) }; // the middle note was deleted
    f.removed = { { 1.5, 2.0 } };
    const auto out = f.render (0.0, 3.0)[0];
    const auto& src = f.src();
    CHECK (rmsOf (out, fs, 1.52, 1.98) == 0.0);
    CHECK (std::equal (out.begin(), out.begin() + 60000, src.begin()));
    CHECK (std::equal (out.begin() + 100000, out.end(), src.begin() + 100000));

    // a note that still uses that audio (a pasted copy) plays it
    f.notes.insert (f.notes.begin() + 1, makeNote (4, 1.5, 2.0, 60.0f));
    const auto again = f.render (0.0, 3.0)[0];
    CHECK (std::equal (again.begin(), again.end(), src.begin()));
}

namespace
{
// A note recorded without its attack and release: the source starts and ends at full level in the middle of
// a waveform (a transfer that began late, or a pass that stopped early). passes > 1 repeats it with
// zero-filled gaps in between, the way transfer passes are merged, and lists the passes as material.
Fixture hotEdges (int passes = 1, double gap = 0.3)
{
    Scene full;
    full.dur = 1.5;
    full.parts = { voiced (0.1, 1.3, 57.0) };
    const auto x = renderScene (full);
    const auto peakNear = [&] (double t)
    {
        const auto a = (std::size_t) std::llround (t * fs);
        std::size_t best = a;
        for (std::size_t i = a; i < a + 200; ++i)
            if (std::abs (x[i]) > std::abs (x[best])) best = i;
        return best;
    };
    const std::size_t a = peakNear (0.14), b = peakNear (1.2); // after the attack, before the release
    const double len = double (b - a) / fs;
    const auto gapLen = (std::size_t) std::llround (gap * fs);

    Fixture f;
    f.audio->sampleRate = fs;
    f.audio->channels.emplace_back();
    auto& y = f.audio->channels[0];
    Scene sc;
    for (int k = 0; k < passes; ++k)
    {
        if (k > 0) y.insert (y.end(), gapLen, 0.0f);
        const double t0 = double (y.size()) / fs;
        y.insert (y.end(), x.begin() + (std::ptrdiff_t) a, x.begin() + (std::ptrdiff_t) b);
        sc.parts.push_back (voiced (t0, t0 + len, 57.0));
        f.notes.push_back (makeNote ((NoteId) (k + 1), t0, t0 + len, 57.0f));
        if (passes > 1) f.material.push_back ({ t0, t0 + len });
    }
    sc.dur = double (y.size()) / fs;
    *f.pitch = trackOf (sc, y);
    f.prepare();
    return f;
}

double peakOf (const std::vector<float>& x, std::size_t a = 0, std::size_t b = ~(std::size_t) 0)
{
    double m = 0.0;
    for (std::size_t i = a; i < std::min (b, x.size()); ++i) m = std::max (m, (double) std::abs (x[i]));
    return m;
}
} // namespace

VM_TEST ("a note whose source starts and ends at full level fades in and out when moved into silence")
{
    auto f = hotEdges();
    const auto& src = f.src();
    const double peak = peakOf (src), step = maxJump (src);
    CHECK (std::abs (src.front()) > 0.8 * peak); // the source really starts and ends hot
    CHECK (std::abs (src.back()) > 0.8 * peak);

    const double len = double (src.size()) / fs;
    f.notes[0].start = 1.5;
    f.notes[0].end = 1.5 + len;
    const auto out = f.render (0.0, len + 2.0)[0];
    const auto d0 = (std::size_t) std::llround (1.5 * fs), d1 = d0 + src.size();
    std::printf ("    source step %.3f, edge samples %.4f / %.4f, jumps in %.3f out %.3f\n", step, out[d0], out[d1 - 1],
                 maxJump (out, d0 - 1, d0 + 1000), maxJump (out, d1 - 1000, d1 + 1));
    CHECK (peakOf (out, 0, d0) == 0.0);    // nothing before the moved note (its old place included)
    CHECK (peakOf (out, d1) == 0.0);       // nor after it
    CHECK (std::abs (out[d0]) < 0.02 * peak); // starts from silence ...
    CHECK (std::abs (out[d1 - 1]) < 0.02 * peak); // ... and ends in it
    CHECK (maxJump (out, d0 - 1, d0 + 1000) < 1.2 * step); // without a step
    CHECK (maxJump (out, d1 - 1000, d1 + 1) < 1.2 * step);
    CHECK_NEAR (rmsOf (out, fs, 1.6, 1.4 + len) / rmsOf (src, fs, 0.1, len - 0.1), 1.0, 0.03);

    // chunk independence across the fades
    const auto t0 = double (d0 - 300) / fs, t1 = double (d1 + 300) / fs;
    const auto edgeA = f.render (t0, 1.5 + 0.002)[0], edgeB = f.render (1.5 + 0.002, t1)[0];
    std::vector<float> joined (edgeA);
    joined.insert (joined.end(), edgeB.begin(), edgeB.end());
    const auto whole = f.render (t0, t1)[0];
    CHECK (maxDiff (joined, whole) == 0.0);

    // the same at the edges of a material range: the zero-filled gap between two transfer passes is not audio
    auto g = hotEdges (2);
    const auto& src2 = g.src();
    const double s0 = g.notes[1].srcStart, len2 = g.notes[1].srcEnd - s0;
    g.notes[1].start = g.notes[1].srcEnd + 0.5;
    g.notes[1].end = g.notes[1].start + len2;
    const auto out2 = g.render (0.0, g.notes[1].end + 0.5)[0];
    const auto e0 = (std::size_t) std::llround (g.notes[1].start * fs), e1 = (std::size_t) std::llround (g.notes[1].end * fs);
    std::printf ("    material edges %.4f / %.4f, jumps in %.3f out %.3f\n", out2[e0], out2[e1 - 1],
                 maxJump (out2, e0 - 1, e0 + 1000), maxJump (out2, e1 - 1000, e1 + 1));
    CHECK (std::abs (src2[(std::size_t) std::llround (s0 * fs)]) > 0.8 * peak);
    CHECK (std::abs (out2[e0]) < 0.02 * peak);
    CHECK (std::abs (out2[e1 - 1]) < 0.02 * peak);
    CHECK (maxJump (out2, e0 - 1, e0 + 1000) < 1.2 * step);
    CHECK (maxJump (out2, e1 - 1000, e1 + 1) < 1.2 * step);
    // the first pass is untouched
    const auto firstEnd = (std::size_t) std::llround (g.notes[0].srcEnd * fs);
    CHECK (std::equal (out2.begin(), out2.begin() + (std::ptrdiff_t) firstEnd, src2.begin()));
}

VM_TEST ("unedited notes at the edges of the source and of material ranges are unchanged")
{
    for (const int passes : { 1, 2 })
    {
        auto f = hotEdges (passes);
        const auto& src = f.src();
        const double len = double (src.size()) / fs;
        const auto out = f.render (0.0, len)[0];
        CHECK (out.size() == src.size());
        CHECK (maxDiff (out, src) == 0.0);
        // and with the whole track moved on the timeline
        for (auto& n : f.notes)
        {
            n.start += 1.0;
            n.end += 1.0;
        }
        const auto shifted = f.render (1.0, 1.0 + len, 0.0, 1.0)[0];
        CHECK (maxDiff (shifted, src) == 0.0);
    }
}

VM_TEST ("a note placed next to audio that was moved away does not bring it back")
{
    // two passes: a note A recorded without its attack and release (hot at both ends), and a phrase B at 1.2-2.6 s
    const auto make = []
    {
        auto f = hotEdges();
        const double lenA = f.notes[0].srcEnd;
        Scene sc;
        sc.dur = 2.8;
        sc.parts = { voiced (1.2, 2.6, 60.0) };
        const auto b = renderScene (sc);
        auto& y = f.audio->channels[0];
        y.resize (b.size(), 0.0f);
        for (std::size_t i = 0; i < y.size(); ++i) y[i] += b[i];
        sc.parts.insert (sc.parts.begin(), voiced (0.0, lenA, 57.0));
        *f.pitch = trackOf (sc, y);
        f.prepare();
        f.material = { { 0.0, lenA }, { 1.15, 2.8 } };
        return f;
    };
    const auto split = [] (Fixture& f, double t)
    {
        const auto whole = f.render (t - 0.03, t + 0.03)[0];
        auto joined = f.render (t - 0.03, t + 0.001)[0];
        const auto b = f.render (t + 0.001, t + 0.03)[0];
        joined.insert (joined.end(), b.begin(), b.end());
        return maxDiff (joined, whole);
    };
    const auto at = [] (double t) { return (std::size_t) std::llround (t * fs); };

    // B is split at 1.6 s; its second half is moved away, and A (muted, to hear only what leaks) is moved
    // to start where that half was. Before A starts, B's first half must not play into the moved-away audio.
    {
        auto f = make();
        const double lenA = f.notes[0].srcEnd;
        const double peak = peakOf (f.src());
        auto a = makeNote (1, 1.6, 1.6 + lenA, 57.0f);
        a.srcStart = 0.0;
        a.srcEnd = lenA;
        a.muted = true;
        auto b2 = makeNote (3, 4.0, 5.0, 60.0f);
        b2.srcStart = 1.6;
        b2.srcEnd = 2.6;
        f.notes = { makeNote (2, 1.2, 1.6, 60.0f), a, b2 };
        const auto out = f.render (0.0, 5.5)[0];
        std::printf ("    leak after the edge %.6f, B1 ends at %.4f\n", peakOf (out, at (1.6), at (2.7)), out[at (1.6) - 1]);
        CHECK (peakOf (out, at (1.6), at (2.7)) == 0.0);
        CHECK (std::abs (out[at (1.6) - 1]) < 0.02 * peak);
        CHECK (std::equal (out.begin() + (std::ptrdiff_t) at (1.2), out.begin() + (std::ptrdiff_t) at (1.59), f.src().begin() + (std::ptrdiff_t) at (1.2)));
        CHECK (peakOf (out, at (4.1), at (4.9)) > 0.5 * peak); // the moved half plays where it was moved to
        f.notes[1].muted = false;
        CHECK (split (f, 1.6) == 0.0);
    }

    // the mirror: B's first half is moved away and A is moved to end where B's second half starts
    {
        auto f = make();
        const double lenA = f.notes[0].srcEnd;
        const double peak = peakOf (f.src());
        auto a = makeNote (1, 1.6 - lenA, 1.6, 57.0f);
        a.srcStart = 0.0;
        a.srcEnd = lenA;
        a.muted = true;
        auto b1 = makeNote (2, 4.0, 4.4, 60.0f);
        b1.srcStart = 1.2;
        b1.srcEnd = 1.6;
        f.notes = { a, makeNote (3, 1.6, 2.6, 60.0f), b1 };
        const auto out = f.render (0.0, 5.0)[0];
        std::printf ("    leak before the edge %.6f, B2 starts at %.4f\n", peakOf (out, 0, at (1.6)), out[at (1.6)]);
        CHECK (peakOf (out, 0, at (1.6)) == 0.0);
        CHECK (std::abs (out[at (1.6)]) < 0.02 * peak);
        CHECK (std::equal (out.begin() + (std::ptrdiff_t) at (1.61), out.begin() + (std::ptrdiff_t) at (2.6), f.src().begin() + (std::ptrdiff_t) at (1.61)));
        f.notes[0].muted = false;
        CHECK (split (f, 1.6) == 0.0);
    }
}

VM_TEST ("two notes that both have no audio beyond their shared edge fade into each other without a step")
{
    // note 0 ends hot at the end of the first pass; note 1 starts hot at the start of the second and is moved onto it
    auto f = hotEdges (2);
    const auto& src = f.src();
    const double peak = peakOf (src), step = maxJump (src);
    const double len = f.notes[1].srcEnd - f.notes[1].srcStart;
    f.notes[1].start = f.notes[0].end;
    f.notes[1].end = f.notes[0].end + len;
    const auto out = f.render (0.0, f.notes[1].end + 0.2)[0];
    const auto b = (std::size_t) std::llround (f.notes[0].end * fs);
    const auto h = (std::size_t) std::llround (0.004 * fs);
    std::printf ("    edge samples %.4f / %.4f, jump %.3f\n", out[b - 1], out[b], maxJump (out, b - 1000, b + 1000));
    CHECK (std::abs (out[b - 1]) < 0.02 * peak);
    CHECK (std::abs (out[b]) < 0.02 * peak);
    CHECK (maxJump (out, b - 1000, b + 1000) < 1.2 * step);
    CHECK (std::equal (out.begin(), out.begin() + (std::ptrdiff_t) (b - 2 * h - 1), src.begin())); // note 0 untouched before its fade
    // chunk independence across the edge
    for (const std::ptrdiff_t d : { -300, -1, 0, 1, 200 })
    {
        const double t0 = double (b - 2000) / fs, t1 = double (b + 2000) / fs, tm = double (std::ptrdiff_t (b) + d) / fs;
        const auto whole = f.render (t0, t1)[0];
        auto joined = f.render (t0, tm)[0];
        const auto rest = f.render (tm, t1)[0];
        joined.insert (joined.end(), rest.begin(), rest.end());
        CHECK (maxDiff (joined, whole) == 0.0);
    }
}

VM_TEST ("noteRuns joins notes that overlap or touch and splits at real gaps")
{
    const auto same = [] (const std::vector<SourceRange>& got, const std::vector<SourceRange>& want)
    {
        if (got.size() != want.size()) return false;
        for (std::size_t i = 0; i < got.size(); ++i)
            if (got[i].start != want[i].start || got[i].end != want[i].end) return false;
        return true;
    };

    CHECK (noteRuns ({}).empty());
    // overlapping, touching, and a gap far below a sample: one run
    CHECK (same (noteRuns ({ makeNote (1, 0.0, 1.0, 60), makeNote (2, 0.8, 1.5, 62) }), { { 0.0, 1.5 } }));
    CHECK (same (noteRuns ({ makeNote (1, 0.0, 1.0, 60), makeNote (2, 1.0, 2.0, 62) }), { { 0.0, 2.0 } }));
    CHECK (same (noteRuns ({ makeNote (1, 0.0, 1.0, 60), makeNote (2, 1.0 + 1.0e-7, 2.0, 62) }), { { 0.0, 2.0 } }));
    // a millisecond apart: two runs
    CHECK (same (noteRuns ({ makeNote (1, 0.0, 1.0, 60), makeNote (2, 1.001, 2.0, 62) }), { { 0.0, 1.0 }, { 1.001, 2.0 } }));
    // a note inside another does not end the run early
    CHECK (same (noteRuns ({ makeNote (1, 0.0, 3.0, 60), makeNote (2, 1.0, 2.0, 62), makeNote (3, 3.0, 4.0, 64) }),
                 { { 0.0, 4.0 } }));
    // unsorted input: sorted runs
    CHECK (same (noteRuns ({ makeNote (3, 5.0, 6.0, 64), makeNote (1, 0.0, 1.0, 60), makeNote (2, 1.0, 2.0, 62) }),
                 { { 0.0, 2.0 }, { 5.0, 6.0 } }));
    // NaN and reversed notes are ignored; a zero-length note joins a run it touches or is a run of its own
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK (same (noteRuns ({ makeNote (1, nan, 1.0, 60), makeNote (2, 0.5, nan, 60), makeNote (3, 2.0, 1.0, 60),
                             makeNote (4, 3.0, 4.0, 62), makeNote (5, 4.0, 4.0, 62), makeNote (6, 7.0, 7.0, 62) }),
                 { { 3.0, 4.0 }, { 7.0, 7.0 } }));
}
