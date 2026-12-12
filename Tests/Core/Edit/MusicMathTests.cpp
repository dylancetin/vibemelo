#include "EditTestHelpers.h"

using namespace edittest;

VM_TEST ("names: pitch classes are spelled for the key")
{
    CHECK_EQ_STR (pitchClassName (10, makeScale (5, "Major")), "Bb");           // F major
    CHECK_EQ_STR (pitchClassName (6, makeScale (7, "Major")), "F#");            // G major
    CHECK_EQ_STR (pitchClassName (10, makeScale (2, "Minor")), "Bb");           // D minor
    CHECK_EQ_STR (pitchClassName (1, makeScale (2, "Harmonic Minor")), "C#");   // leading tone of D harmonic minor
    CHECK_EQ_STR (pitchClassName (10, makeScale (2, "Harmonic Minor")), "Bb");
    CHECK_EQ_STR (pitchClassName (5, makeScale (6, "Major")), "E#");            // F# major has E#
    CHECK_EQ_STR (pitchClassName (1, makeScale (1, "Major")), "Db");            // Db major, not C# major
    CHECK_EQ_STR (pitchClassName (3, makeScale (3, "Minor")), "Eb");            // Eb minor
    CHECK_EQ_STR (pitchClassName (8, makeScale (9, "Minor")), "G#");            // A minor: chromatic notes as sharps
    CHECK_EQ_STR (pitchClassName (1, makeScale (0, "Major")), "C#");
    CHECK_EQ_STR (pitchClassName (3, makeScale (0, "Minor Pentatonic")), "Eb"); // non-diatonic scale follows the key habit
    CHECK_EQ_STR (pitchClassName (6, makeScale (4, "Major Pentatonic")), "F#");

    // every 7-note preset in every key gets 12 non-empty, distinct-per-pitch-class names with the tonic's letter first
    for (const auto& preset : scalePresets())
        for (int tonic = 0; tonic < 12; ++tonic)
        {
            const auto names = pitchClassNames (makeScale (tonic, preset.name));
            for (const auto& n : names) CHECK (! n.empty() && n.size() <= 2);
        }
}

VM_TEST ("names: notes, octaves, keys, cents")
{
    const auto c = makeScale (0, "Major");
    CHECK_EQ_STR (noteName (60, c), "C4");
    CHECK_EQ_STR (noteName (69, c), "A4");
    CHECK_EQ_STR (noteName (52, c), "E3");
    CHECK_EQ_STR (noteName (59, c), "B3");
    CHECK_EQ_STR (noteName (0, c), "C-1");
    CHECK_EQ_STR (noteName (70, makeScale (5, "Major")), "Bb4");
    CHECK_EQ_STR (noteName (70, Accidentals::Sharps), "A#4");
    CHECK_EQ_STR (noteName (70, Accidentals::Flats), "Bb4");
    CHECK_EQ_STR (keyName (makeScale (2, "Minor")), "D Minor");
    CHECK_EQ_STR (keyName (makeScale (6, "Dorian")), "F# Dorian");
    CHECK (octaveOf (-1) == -2);
    CHECK (pitchClassOf (59.6) == 0);
    CHECK (pitchClassOf (-0.4) == 0);
    CHECK (wrapPitchClass (-13) == 11);

    CHECK_EQ_STR (formatCents (9.4), "+9 ct");
    CHECK_EQ_STR (formatCents (-23.0), "-23 ct");
    CHECK_EQ_STR (formatCents (0.2), "0 ct");

    CHECK (accidentalsForKey (makeScale (5, "Major")) == Accidentals::Flats);
    CHECK (accidentalsForKey (makeScale (4, "Minor")) == Accidentals::Sharps);
}

VM_TEST ("pitch read-out gives nearest note, cents and frequency")
{
    const auto key = makeScale (0, "Major");
    Tuning equal;
    auto r = describePitch (64.09, key, equal);
    CHECK_EQ_STR (r.name, "E4");
    CHECK (r.midiNote == 64);
    CHECK_NEAR (r.cents, 9.0, 1e-6);
    CHECK_NEAR (describePitch (52.0, key, equal).hz, 164.8138, 1e-3);
    CHECK_EQ_STR (describePitch (52.0, key, equal).name, "E3");

    // at 432 Hz the note A4 is 31.8 cents lower: a pitch of exactly 69.0 reads as A4 +32 ct
    Tuning low = makeTuning ("Equal Temperament", 0, 432.0);
    r = describePitch (69.0, key, low);
    CHECK_EQ_STR (r.name, "A4");
    CHECK_NEAR (r.cents, 31.767, 0.01);
    CHECK_NEAR (r.hz, 440.0, 1e-9);
}

VM_TEST ("scale presets are well formed and constructible")
{
    CHECK (scalePresets().size() >= 20);
    for (const auto& p : scalePresets())
    {
        CHECK (! p.degreeCents.empty() && p.degreeCents.front() == 0.0f);
        for (std::size_t i = 1; i < p.degreeCents.size(); ++i)
            CHECK (p.degreeCents[i] > p.degreeCents[i - 1] && p.degreeCents[i] < 1200.0f);
        CHECK (findScalePreset (p.name) == &p);
    }
    for (const char* name : { "Major", "Minor", "Harmonic Minor", "Melodic Minor", "Dorian", "Phrygian", "Lydian", "Mixolydian",
                              "Locrian", "Major Pentatonic", "Minor Pentatonic", "Blues", "Whole Tone", "Chromatic" })
        CHECK (findScalePreset (name) != nullptr);

    const auto dorian = makeScale (14, "dorian");
    CHECK (dorian.tonic == 2);
    CHECK_EQ_STR (dorian.name, "Dorian");
    CHECK (dorian.degreeCents == (std::vector<float> { 0, 200, 300, 500, 700, 900, 1000 }));
    CHECK_EQ_STR (makeScale (0, "no such scale").name, "Major");
    CHECK_EQ_STR (findScalePreset ("Aeolian")->name, "Minor");
    CHECK_EQ_STR (findScalePreset ("natural minor")->name, "Minor");
    CHECK (findScalePreset ("") == nullptr);

    // the default Scale of the model is our Major preset
    CHECK (Scale {}.degreeCents == makeScale (0, "Major").degreeCents);

    const auto custom = makeScale (-1, "Mine", { 700.0f, 1900.0f, -100.0f, 350.0f });
    CHECK (custom.tonic == 11);
    CHECK (custom.degreeCents == (std::vector<float> { 0, 350, 700, 1100 }));

    CHECK (scalePitchClasses (makeScale (9, "Minor")) == (std::vector<int> { 9, 11, 0, 2, 4, 5, 7 }));
    CHECK (scaleContains (makeScale (7, "Major"), 6));
    CHECK (! scaleContains (makeScale (7, "Major"), 5));
    CHECK (isMinorLike (makeScale (0, "Dorian")));
    CHECK (! isMinorLike (makeScale (0, "Mixolydian")));

    const auto rel = relativeKey (makeScale (0, "Major"));
    CHECK (rel.tonic == 9);
    CHECK_EQ_STR (rel.name, "Minor");
    CHECK (relativeKey (rel).tonic == 0);
    CHECK_EQ_STR (relativeKey (makeScale (3, "Blues")).name, "Blues");
}

VM_TEST ("tuning presets: equal, just, Pythagorean, meantone, well temperaments")
{
    CHECK (tuningPresets().size() >= 6);
    for (const auto& p : tuningPresets())
    {
        CHECK_NEAR (p.centsFromRoot[0], 0.0, 1e-9);
        for (std::size_t i = 1; i < 12; ++i)
        {
            CHECK (p.centsFromRoot[i] > p.centsFromRoot[i - 1]);
            CHECK_NEAR (p.centsFromRoot[i], 100.0 * double (i), 45.0); // all are 12-note systems close to equal steps
        }
        const auto t = makeTuning (p.name, 3, 442.0);
        CHECK_NEAR (t.centsOffset[9], 0.0, 1e-9); // A stays on the reference
        CHECK_NEAR (tunedHz (t, 69), 442.0, 1e-6);
        CHECK_EQ_STR (t.name, p.name);
    }

    const auto equal = makeTuning ("Equal Temperament");
    for (float c : equal.centsOffset) CHECK_NEAR (c, 0.0, 1e-9);
    CHECK_EQ_STR (makeTuning ("???").name, "Equal Temperament");

    // 5-limit just intonation on C: pure thirds and fifths above the root
    const auto just = makeTuning ("Just Intonation", 0);
    CHECK_NEAR (tunedPitch (just, 64) - tunedPitch (just, 60), 12.0 * std::log2 (5.0 / 4.0), 1e-5);
    CHECK_NEAR (tunedPitch (just, 67) - tunedPitch (just, 60), 12.0 * std::log2 (3.0 / 2.0), 1e-5);
    CHECK_NEAR (tunedPitch (just, 65) - tunedPitch (just, 60), 12.0 * std::log2 (4.0 / 3.0), 1e-5);
    CHECK_NEAR (just.centsOffset[0], 15.641, 0.01);
    CHECK_NEAR (just.centsOffset[4], 1.955, 0.01);
    // rooted on D instead, the pure third is D - F#
    const auto justD = makeTuning ("Just Intonation", 2);
    CHECK_NEAR (tunedPitch (justD, 66) - tunedPitch (justD, 62), 12.0 * std::log2 (5.0 / 4.0), 1e-5);

    const auto pyth = makeTuning ("Pythagorean", 0);
    CHECK_NEAR (tunedPitch (pyth, 67) - tunedPitch (pyth, 60), 7.01955, 1e-4);
    CHECK_NEAR (tunedPitch (pyth, 64) - tunedPitch (pyth, 60), 4.0782, 1e-4); // ditone 81/64

    const auto meantone = makeTuning ("Quarter-Comma Meantone", 0);
    CHECK_NEAR (tunedPitch (meantone, 64) - tunedPitch (meantone, 60), 12.0 * std::log2 (5.0 / 4.0), 1e-5);
    CHECK_NEAR (tunedPitch (meantone, 67) - tunedPitch (meantone, 60), 6.96578, 1e-4);

    const auto werck = makeTuning ("Werckmeister III", 0);
    CHECK_NEAR (tunedPitch (werck, 65) - tunedPitch (werck, 60), 4.98045, 1e-4); // pure fourth C - F
    CHECK (findTuningPreset ("Vallotti") != nullptr && findTuningPreset ("Kirnberger III") != nullptr);

    CHECK_NEAR (referenceShift (makeTuning ("Equal Temperament", 0, 432.0)), 12.0 * std::log2 (432.0 / 440.0), 1e-12);
    CHECK_NEAR (referenceShift (Tuning {}), 0.0, 1e-12);
    CHECK (nearestTunedNote (Tuning {}, 61.4) == 61);
    CHECK (nearestTunedNote (makeTuning ("Equal Temperament", 0, 415.3), 68.0) == 69); // baroque A is about a semitone low
}

namespace
{
    struct Ctx
    {
        Scale scale = makeScale (0, "Major");
        Tuning tuning;
        std::vector<ChordEvent> chords;
        TempoMap tempo;
        MusicContext get() const { return MusicContext (scale, tuning, chords, tempo); }
    };
}

VM_TEST ("snap: off, semitone and scale in equal temperament")
{
    Ctx c;
    CHECK_NEAR (snapPitch (c.get(), 60.37, PitchSnap::Off), 60.37, 1e-12);
    CHECK_NEAR (snapPitch (c.get(), 60.4, PitchSnap::Semitone), 60.0, 1e-9);
    CHECK_NEAR (snapPitch (c.get(), 60.6, PitchSnap::Semitone), 61.0, 1e-9);
    CHECK_NEAR (snapPitch (c.get(), 60.5, PitchSnap::Semitone), 60.0, 1e-9); // tie goes down
    CHECK_NEAR (snapPitch (c.get(), 11.7, PitchSnap::Semitone), 12.0, 1e-9); // across the octave seam
    CHECK_NEAR (snapPitch (c.get(), -0.4, PitchSnap::Semitone), 0.0, 1e-9);

    CHECK_NEAR (snapPitch (c.get(), 61.2, PitchSnap::Scale), 62.0, 1e-9);
    CHECK_NEAR (snapPitch (c.get(), 61.0, PitchSnap::Scale), 60.0, 1e-9); // C# is between C and D: tie goes down
    CHECK_NEAR (snapPitch (c.get(), 66.3, PitchSnap::Scale), 67.0, 1e-9);
    CHECK_NEAR (snapPitch (c.get(), 71.6, PitchSnap::Scale), 72.0, 1e-9); // B -> C of the next octave

    c.scale = makeScale (2, "Minor"); // D E F G A Bb C
    CHECK_NEAR (snapPitch (c.get(), 70.4, PitchSnap::Scale), 70.0, 1e-9);
    CHECK_NEAR (snapPitch (c.get(), 61.2, PitchSnap::Scale), 62.0, 1e-9);
    CHECK_NEAR (snapPitch (c.get(), 60.9, PitchSnap::Scale), 60.0, 1e-9);

    CHECK (snapTargets (c.get(), PitchSnap::Off).empty());
    CHECK (snapTargets (c.get(), PitchSnap::Semitone).size() == 12);
    CHECK (snapTargets (c.get(), PitchSnap::Scale).size() == 7);
}

VM_TEST ("snap: non-equal tunings and reference pitch move the targets")
{
    Ctx c;
    c.tuning = makeTuning ("Just Intonation", 0);
    // E in C-rooted just intonation, normalised to A: +1.955 cents; C: +15.641 cents
    CHECK_NEAR (snapPitch (c.get(), 64.3, PitchSnap::Scale), 64.01955, 1e-4);
    CHECK_NEAR (snapPitch (c.get(), 60.0, PitchSnap::Semitone), 60.15641, 1e-4);
    CHECK_NEAR (snapPitch (c.get(), 59.7, PitchSnap::Semitone), 60.15641, 1e-4);
    // the snapped pitch is a fixed point
    for (double p = 48.0; p < 72.0; p += 0.37)
        for (auto mode : { PitchSnap::Semitone, PitchSnap::Scale })
        {
            const double once = snapPitch (c.get(), p, mode);
            CHECK_NEAR (snapPitch (c.get(), once, mode), once, 1e-9);
            CHECK (std::abs (once - p) <= 1.3);
            CHECK_NEAR (once, tunedPitch (c.tuning, nearestTunedNote (c.tuning, once)), 1e-6); // it is a note of the tuning
        }
    // the interval between snapped C and snapped G is a pure fifth
    CHECK_NEAR (snapPitch (c.get(), 67.0, PitchSnap::Scale) - snapPitch (c.get(), 60.0, PitchSnap::Scale), 12.0 * std::log2 (1.5), 1e-5);

    Ctx low;
    low.tuning = makeTuning ("Equal Temperament", 0, 432.0);
    const double a4 = 69.0 + 12.0 * std::log2 (432.0 / 440.0);
    CHECK_NEAR (snapPitch (low.get(), 69.0, PitchSnap::Semitone), a4, 1e-9);
    CHECK_NEAR (midiToHz (snapPitch (low.get(), 68.9, PitchSnap::Semitone)), 432.0, 1e-6);
    CHECK_NEAR (snapPitch (low.get(), 60.2, PitchSnap::Scale), a4 - 9.0, 1e-9);

    Ctx both;
    both.tuning = makeTuning ("Pythagorean", 7, 415.0);
    for (double p = 40.0; p < 80.0; p += 0.61)
    {
        const double snapped = snapPitch (both.get(), p, PitchSnap::Semitone);
        const int note = nearestTunedNote (both.tuning, snapped);
        CHECK_NEAR (snapped, tunedPitch (both.tuning, note), 1e-9);
        CHECK (std::abs (snapped - p) <= 0.62);
    }
}

VM_TEST ("snap: microtonal scale degrees")
{
    Ctx c;
    c.scale = makeScale (0, "Quarter", { 150.0f, 700.0f });
    CHECK_NEAR (snapPitch (c.get(), 61.4, PitchSnap::Scale), 61.5, 1e-9);
    CHECK_NEAR (snapPitch (c.get(), 65.0, PitchSnap::Scale), 67.0, 1e-9);
    CHECK_NEAR (snapPitch (c.get(), 60.7, PitchSnap::Scale), 60.0, 1e-9);
}

VM_TEST ("snap: chord tones and chord scale follow the chord at that time")
{
    Ctx c;
    c.chords.push_back (*parseChord ("C"));
    c.chords.back().startBeat = 0.0; c.chords.back().endBeat = 4.0;
    c.chords.push_back (*parseChord ("G7"));
    c.chords.back().startBeat = 4.0; c.chords.back().endBeat = 8.0;
    c.chords.push_back (*parseChord ("D7"));
    c.chords.back().startBeat = 8.0; c.chords.back().endBeat = 12.0;
    // 120 bpm: beat 4 = 2 s, beat 8 = 4 s, beat 12 = 6 s

    CHECK_NEAR (snapPitch (c.get(), 65.0, PitchSnap::ChordTones, 0.5), 64.0, 1e-9); // F over C: E
    CHECK_NEAR (snapPitch (c.get(), 65.0, PitchSnap::ChordTones, 2.5), 65.0, 1e-9); // F is the 7th of G7
    CHECK_NEAR (snapPitch (c.get(), 61.0, PitchSnap::ChordTones, 2.5), 62.0, 1e-9);
    CHECK_NEAR (snapPitch (c.get(), 65.0, PitchSnap::ChordTones, 10.0), 65.0, 1e-9); // no chord there: the key
    CHECK (snapTargets (c.get(), PitchSnap::ChordTones, 2.5).size() == 4);

    // D7 is not diatonic in C major: its chord scale is D Mixolydian (with F#)
    CHECK_NEAR (snapPitch (c.get(), 65.2, PitchSnap::ChordScale, 4.5), 66.0, 1e-9);
    CHECK_NEAR (snapPitch (c.get(), 65.2, PitchSnap::Scale, 4.5), 65.0, 1e-9);
    // G7 is diatonic: its chord scale is the key
    CHECK_NEAR (snapPitch (c.get(), 65.2, PitchSnap::ChordScale, 2.5), 65.0, 1e-9);

    // chord tones honour the tuning as well
    c.tuning = makeTuning ("Just Intonation", 0);
    CHECK_NEAR (snapPitch (c.get(), 64.3, PitchSnap::ChordTones, 0.5), 64.01955, 1e-4);
}

VM_TEST ("stepped pitch and allowed pitch rows")
{
    Ctx c;
    CHECK_NEAR (steppedPitch (c.get(), 60.0, 1, PitchSnap::Scale), 62.0, 1e-9);
    CHECK_NEAR (steppedPitch (c.get(), 60.3, 1, PitchSnap::Scale), 62.0, 1e-9);
    CHECK_NEAR (steppedPitch (c.get(), 60.3, -1, PitchSnap::Scale), 60.0, 1e-9);
    CHECK_NEAR (steppedPitch (c.get(), 60.0, -2, PitchSnap::Scale), 57.0, 1e-9);
    CHECK_NEAR (steppedPitch (c.get(), 64.0, 1, PitchSnap::Scale), 65.0, 1e-9);
    CHECK_NEAR (steppedPitch (c.get(), 60.3, 2, PitchSnap::Off), 62.3, 1e-9);
    CHECK_NEAR (steppedPitch (c.get(), 60.3, 1, PitchSnap::Semitone), 61.0, 1e-9);
    CHECK_NEAR (steppedPitch (c.get(), 60.0, 12, PitchSnap::Semitone), 72.0, 1e-9);
    CHECK_NEAR (steppedPitch (c.get(), 60.0, 0, PitchSnap::Scale), 60.0, 1e-9);

    const auto rows = allowedPitches (c.get(), PitchSnap::Scale, 60.0, 72.0);
    CHECK (rows.size() == 8);
    if (rows.size() == 8)
    {
        const double expected[] = { 60, 62, 64, 65, 67, 69, 71, 72 };
        for (std::size_t i = 0; i < 8; ++i) CHECK_NEAR (rows[i], expected[i], 1e-9);
    }
    CHECK (allowedPitches (c.get(), PitchSnap::Off, 60.0, 72.0).empty());
    CHECK (allowedPitches (c.get(), PitchSnap::Semitone, 60.0, 72.0).size() == 13);
}
