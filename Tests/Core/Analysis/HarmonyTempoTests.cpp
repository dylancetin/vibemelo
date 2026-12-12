#include "AnalysisTestHelpers.h"
#include "TestKit.h"

using namespace vm;
using vmtest::Synth;

namespace
{
Note pitchedNote (double start, double end, float pitch)
{
    Note n;
    n.srcStart = n.start = start;
    n.srcEnd = n.end = end;
    n.detectedPitch = pitch;
    return n;
}

/** One bar (2 s at 120 bpm, 4/4) arpeggiating the given pitches as equal notes. */
void addBar (Track& t, int bar, std::initializer_list<int> pitches)
{
    const double len = 2.0 / double (pitches.size());
    int i = 0;
    for (int p : pitches)
    {
        t.notes.push_back (pitchedNote (2.0 * bar + len * i, 2.0 * bar + len * (i + 1), float (p)));
        ++i;
    }
}
}

VM_TEST ("key detection on scales")
{
    const int majorSteps[] = { 0, 2, 4, 5, 7, 9, 11, 12, 11, 9, 7, 5, 4, 2, 0 };
    const int minorSteps[] = { 0, 2, 3, 5, 7, 8, 10, 12, 10, 8, 7, 5, 3, 2, 0 };
    for (int tonic : { 0, 2, 7, 10 })
        for (int minor = 0; minor < 2; ++minor)
        {
            Track t;
            double time = 0.0;
            int i = 0;
            for (int step : minor ? minorSteps : majorSteps)
            {
                const double d = (i == 0 || i == 14) ? 1.0 : 0.5; // the scale rests on its tonic
                t.notes.push_back (pitchedNote (time, time + d, float (57 + tonic + step) + 0.1f)); // slightly sharp singer
                time += d;
                ++i;
            }
            t.notes.push_back (pitchedNote (time, time + 3.0, 0.0f));
            t.notes.back().kind = NoteKind::Sibilant; // ignored
            const auto key = detectKey ({ &t });
            CHECK (key.scale.tonic == (9 + tonic) % 12);
            CHECK (key.scale.name == (minor ? "Minor" : "Major"));
            CHECK (key.scale.degreeCents.size() == 7);
            CHECK_NEAR (key.scale.degreeCents[2], minor ? 300.0 : 400.0, 1.0e-6);
            CHECK (key.confidence > 0.3f && key.confidence <= 1.0f);
        }

    CHECK (detectKey ({}).confidence == 0.0f);
    Track empty;
    CHECK (detectKey ({ &empty, nullptr }).confidence == 0.0f);
}

VM_TEST ("key detection follows pitch edits and works end to end on analysed audio")
{
    // D major scale, analysed from audio
    Synth s (5.0);
    const int steps[] = { 0, 2, 4, 5, 7, 9, 11, 12, 7, 4, 0 };
    for (int i = 0; i < 11; ++i) s.tone (0.2 + 0.4 * i, 0.38, 62.0 + steps[i]);
    Track t;
    t.notes = analyzeAudio (s.audio()).notes;
    CHECK (t.notes.size() == 11);
    auto key = detectKey ({ &t });
    CHECK (key.scale.tonic == 2 && key.scale.name == "Major");

    for (auto& n : t.notes) n.pitchShift = 3.0f; // the user transposes everything up a minor third
    key = detectKey ({ &t });
    CHECK (key.scale.tonic == 5 && key.scale.name == "Major");
}

VM_TEST ("chord detection on arpeggiated triads and sevenths")
{
    TempoMap tempo; // 120 bpm, 4/4: a bar is 2 s = 4 beats
    Track t;
    addBar (t, 0, { 48, 52, 55, 60 });      // C
    addBar (t, 1, { 48, 55, 52, 55 });      // C again -> merged with bar 0
    addBar (t, 2, { 45, 48, 52, 57 });      // Am
    addBar (t, 3, { 53, 57, 60, 57 });      // F
    addBar (t, 4, { 43, 47, 50, 53 });      // G7
    addBar (t, 5, { 52, 55, 60, 55 });      // C/E
    addBar (t, 6, { 60 });                  // a single note: not enough for a chord
    addBar (t, 7, { 50, 53, 57, 60 });      // Dm7
    addBar (t, 8, { 47, 50, 53, 50 });      // Bdim

    const auto chords = detectChords ({ &t }, tempo);
    struct Expected { double start, end; int root; const char* quality; int bass; };
    const Expected expected[] = {
        { 0, 8, 0, "", -1 }, { 8, 12, 9, "m", -1 }, { 12, 16, 5, "", -1 }, { 16, 20, 7, "7", -1 },
        { 20, 24, 0, "", 4 }, { 28, 32, 2, "m7", -1 }, { 32, 36, 11, "dim", -1 } };
    CHECK (chords.size() == 7);
    if (chords.size() != 7)
    {
        for (const auto& c : chords) std::printf ("    %.1f-%.1f root %d '%s' bass %d\n", c.startBeat, c.endBeat, c.root, c.quality.c_str(), c.bass);
        return;
    }
    for (std::size_t i = 0; i < 7; ++i)
    {
        CHECK_NEAR (chords[i].startBeat, expected[i].start, 1.0e-9);
        CHECK_NEAR (chords[i].endBeat, expected[i].end, 1.0e-9);
        CHECK (chords[i].root == expected[i].root);
        CHECK (chords[i].quality == expected[i].quality);
        CHECK (chords[i].bass == expected[i].bass);
        if (i > 0) CHECK (chords[i].startBeat >= chords[i - 1].endBeat);
    }
}

VM_TEST ("chord detection: two chords per bar, several tracks, tempo and time signature")
{
    // 90 bpm, 3/4 from bar 2 on. Bars 0-1 are 4/4 with two chords each; melody and bass on separate tracks.
    TempoMap tempo;
    tempo.tempos = { { 0.0, 90.0 } };
    tempo.signatures = { { 0, 4, 4 }, { 2, 3, 4 } };
    const double beat = 60.0 / 90.0;
    Track melody, bass;
    const auto add = [&] (Track& t, double startBeat, double beats, int pitch)
    {
        t.notes.push_back (pitchedNote (startBeat * beat, (startBeat + beats) * beat, float (pitch)));
    };
    // bar 0: C | G      bar 1: Am | F     bar 2 (3/4): Em     bar 3 (3/4): G
    const int chordsPcs[6][3] = { { 60, 64, 67 }, { 62, 67, 71 }, { 60, 64, 69 }, { 60, 65, 69 }, { 64, 67, 71 }, { 62, 67, 71 } };
    const int roots[6] = { 36, 43, 45, 41, 40, 43 };
    const double starts[6] = { 0, 2, 4, 6, 8, 11 }, lengths[6] = { 2, 2, 2, 2, 3, 3 };
    for (int c = 0; c < 6; ++c)
    {
        add (bass, starts[c], lengths[c], roots[c]);
        for (int k = 0; k < 3; ++k) add (melody, starts[c] + lengths[c] * k / 3.0, lengths[c] / 3.0, chordsPcs[c][k]);
    }
    const auto chords = detectChords ({ &melody, &bass }, tempo);
    const int expectedRoot[6] = { 0, 7, 9, 5, 4, 7 };
    const char* expectedQuality[6] = { "", "", "m", "", "m", "" };
    CHECK (chords.size() == 6);
    for (std::size_t i = 0; i < std::min<std::size_t> (6, chords.size()); ++i)
    {
        CHECK_NEAR (chords[i].startBeat, starts[i], 1.0e-6);
        CHECK_NEAR (chords[i].endBeat, starts[i] + lengths[i], 1.0e-6);
        CHECK (chords[i].root == expectedRoot[i]);
        CHECK (chords[i].quality == expectedQuality[i]);
        CHECK (chords[i].bass == -1);
    }
    CHECK (detectChords ({}, tempo).empty());
}

VM_TEST ("tempo and first beat of a click pattern")
{
    for (double bpm : { 72.0, 100.0, 127.5, 164.0 })
    {
        const double period = 60.0 / bpm, first = 0.31;
        Synth s (16.0);
        for (int i = 0; first + i * period < 15.5; ++i)
        {
            s.hit (first + i * period, i % 4 == 0 ? 0.6f : 0.35f, 0.01);
            if (i % 2 == 0) s.tone (first + i * period, period * 0.9, 45.0 + (i / 2) % 5, 0.1f); // a bass line on top
        }
        const auto t = detectTempo (s.audio());
        CHECK_NEAR (t.bpm, bpm, 0.5);
        CHECK_NEAR (t.firstBeatSeconds, first, 0.02);
        CHECK (t.confidence > 0.2f && t.confidence <= 1.0f);
    }

    AudioData empty;
    const auto none = detectTempo (empty);
    CHECK_NEAR (none.bpm, 120.0, 1.0e-9);
    CHECK (none.confidence == 0.0f);
    Synth silent (5.0);
    CHECK (detectTempo (silent.audio()).confidence == 0.0f);
}
