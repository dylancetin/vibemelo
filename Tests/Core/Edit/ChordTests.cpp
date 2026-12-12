#include "EditTestHelpers.h"

using namespace edittest;

namespace
{
    void expectChord (const char* symbol, int root, const char* quality, int bass, const char* file, int line)
    {
        const auto c = parseChord (symbol);
        if (! c)
        {
            vmtest::fail (file, line, std::string ("did not parse: ") + symbol);
            return;
        }
        if (c->root != root || c->quality != quality || c->bass != bass)
            vmtest::fail (file, line, std::string (symbol) + " parsed as root " + std::to_string (c->root) + " quality \"" + c->quality
                                          + "\" bass " + std::to_string (c->bass));
    }
}
namespace
{
    const Scale& kFlatKey() { static const Scale s = makeScale (8, "Major"); return s; }   // Ab major
    const Scale& kSharpKey() { static const Scale s = makeScale (4, "Major"); return s; }  // E major
}
#define EXPECT_CHORD(symbol, root, quality, bass) expectChord (symbol, root, quality, bass, __FILE__, __LINE__)

VM_TEST ("chord symbols: common spellings parse to canonical form")
{
    EXPECT_CHORD ("Gm7", 7, "m7", -1);
    EXPECT_CHORD ("g-7", 7, "m7", -1);
    EXPECT_CHORD ("G-7", 7, "m7", -1);
    EXPECT_CHORD ("Gmin7", 7, "m7", -1);
    EXPECT_CHORD ("C/E", 0, "", 4);
    EXPECT_CHORD ("E\xC3\xB8", 4, "m7b5", -1);  // Eø
    EXPECT_CHORD ("E\xC3\xB8" "7", 4, "m7b5", -1);
    EXPECT_CHORD ("Bbmaj7", 10, "maj7", -1);
    EXPECT_CHORD ("Asus4", 9, "sus4", -1);
    EXPECT_CHORD ("Asus", 9, "sus4", -1);
    EXPECT_CHORD ("Asus2", 9, "sus2", -1);
    EXPECT_CHORD ("F#m7b5", 6, "m7b5", -1);
    EXPECT_CHORD ("a-7/E", 9, "m7", 4);
    EXPECT_CHORD ("C6/9", 0, "6add9", -1);
    EXPECT_CHORD ("C69", 0, "6add9", -1);
    EXPECT_CHORD ("D5", 2, "5", -1);
    EXPECT_CHORD ("C\xCE\x94", 0, "maj7", -1);   // CΔ
    EXPECT_CHORD ("CM7", 0, "maj7", -1);
    EXPECT_CHORD ("Cma7", 0, "maj7", -1);
    EXPECT_CHORD ("Cmaj", 0, "", -1);
    EXPECT_CHORD ("C", 0, "", -1);
    EXPECT_CHORD ("Co7", 0, "dim7", -1);
    EXPECT_CHORD ("C\xC2\xB0", 0, "dim", -1);    // C°
    EXPECT_CHORD ("Cdim", 0, "dim", -1);
    EXPECT_CHORD ("Cdim7", 0, "dim7", -1);
    EXPECT_CHORD ("C+", 0, "aug", -1);
    EXPECT_CHORD ("Caug", 0, "aug", -1);
    EXPECT_CHORD ("C+7", 0, "aug7", -1);
    EXPECT_CHORD ("C7+5", 0, "aug7", -1);
    EXPECT_CHORD ("C7#5", 0, "aug7", -1);
    EXPECT_CHORD ("Cmin", 0, "m", -1);
    EXPECT_CHORD ("Cm(maj7)", 0, "mMaj7", -1);
    EXPECT_CHORD ("CmMaj7", 0, "mMaj7", -1);
    EXPECT_CHORD ("C7b9", 0, "7b9", -1);
    EXPECT_CHORD ("C7(b9)", 0, "7b9", -1);
    EXPECT_CHORD ("C7-9", 0, "7b9", -1);
    EXPECT_CHORD ("C7#9", 0, "7#9", -1);
    EXPECT_CHORD ("C7#11", 0, "7#11", -1);
    EXPECT_CHORD ("Cmaj7#11", 0, "maj7#11", -1);
    EXPECT_CHORD ("C9", 0, "9", -1);
    EXPECT_CHORD ("C13", 0, "13", -1);
    EXPECT_CHORD ("Cm11", 0, "m11", -1);
    EXPECT_CHORD ("Cmaj9", 0, "maj9", -1);
    EXPECT_CHORD ("Cadd9", 0, "add9", -1);
    EXPECT_CHORD ("Cmadd9", 0, "madd9", -1);
    EXPECT_CHORD ("C7sus4", 0, "7sus4", -1);
    EXPECT_CHORD ("Cm6", 0, "m6", -1);
    EXPECT_CHORD ("C6", 0, "6", -1);
    EXPECT_CHORD ("Db", 1, "", -1);
    EXPECT_CHORD ("d-", 2, "m", -1);
    EXPECT_CHORD ("d", 2, "m", -1);
    EXPECT_CHORD ("Ebm", 3, "m", -1);
    EXPECT_CHORD ("bb", 10, "m", -1);
    EXPECT_CHORD ("B\xE2\x99\xAD", 10, "", -1);        // B♭
    EXPECT_CHORD ("F\xE2\x99\xAF" "m", 6, "m", -1);    // F♯m
    EXPECT_CHORD (" Am7 ", 9, "m7", -1);
    EXPECT_CHORD ("G/B", 7, "", 11);
    EXPECT_CHORD ("G/G", 7, "", -1);
    EXPECT_CHORD ("D/F#", 2, "", 6);
    EXPECT_CHORD ("Cb", 11, "", -1);
    EXPECT_CHORD ("E#", 5, "", -1);
    EXPECT_CHORD ("C(b5)", 0, "(b5)", -1);

    for (const char* bad : { "", " ", "H", "Cxyz", "C/", "7", "C#x", "m7", "C7b", "Cadd", "C#11x", "/E" })
        CHECK (! parseChord (bad).has_value());
}

VM_TEST ("chord symbols: every chord round trips through its text")
{
    const char* qualities[] = { "", "m", "7", "m7", "maj7", "mMaj7", "dim", "dim7", "m7b5", "aug", "aug7", "augmaj7", "sus2", "sus4",
                                "7sus4", "9sus4", "6", "m6", "6add9", "m6add9", "5", "9", "m9", "maj9", "11", "m11", "13", "m13", "maj13",
                                "add9", "madd9", "add11", "7b9", "7#9", "7#11", "7b13", "7b9#11", "maj7#11", "13#11", "m9b5", "7no3",
                                "(b5)", "7b5", "m#5", "mMaj7b5", "maj7add13", "9add11", "sus4b9" };
    int count = 0;
    for (const char* q : qualities)
        for (int root = 0; root < 12; ++root)
            for (int bass : { -1, (root + 4) % 12, (root + 10) % 12 })
            {
                ChordEvent e;
                e.root = root;
                e.quality = q;
                e.bass = bass;
                for (auto notation : { ChordNotation::Standard, ChordNotation::LowercaseMinor })
                    for (const Scale* key : { (const Scale*) nullptr, &kFlatKey(), &kSharpKey() })
                    {
                        const auto text = formatChord (e, key, notation);
                        const auto back = parseChord (text);
                        ++count;
                        if (! back || back->root != e.root || back->quality != e.quality || back->bass != e.bass)
                            vmtest::fail (__FILE__, __LINE__, "round trip failed for \"" + text + "\" (quality " + q + ")");
                    }
            }
    CHECK (count > 8000);
}

VM_TEST ("chord qualities: every structure survives format -> parse")
{
    using Third = ChordSpec::Third;
    using Fifth = ChordSpec::Fifth;
    using Seventh = ChordSpec::Seventh;
    int count = 0;
    for (auto third : { Third::None, Third::Minor, Third::Major, Third::Sus2, Third::Sus4 })
        for (auto fifth : { Fifth::Perfect, Fifth::Diminished, Fifth::Augmented })
            for (auto seventh : { Seventh::None, Seventh::Minor, Seventh::Major, Seventh::Diminished })
                for (int ext : { 0, 9, 11, 13 })
                    for (int flags = 0; flags < 128; ++flags)
                    {
                        ChordSpec s;
                        s.third = third; s.fifth = fifth; s.seventh = seventh; s.extension = ext;
                        s.sixth = flags & 1; s.flat9 = flags & 2; s.sharp9 = flags & 4; s.sharp11 = flags & 8;
                        s.flat13 = flags & 16; s.add9 = flags & 32; s.add11 = flags & 64;
                        const auto text = formatChordQuality (s);
                        const auto back = parseChordQuality (text);
                        ++count;
                        if (! back || formatChordQuality (*back) != text || chordIntervals (*back) != chordIntervals (s))
                        {
                            vmtest::fail (__FILE__, __LINE__, "quality \"" + text + "\" does not survive");
                            return;
                        }
                        // and as part of a full symbol on an awkward root
                        ChordEvent e;
                        e.root = 11;
                        e.quality = text;
                        const auto symbol = formatChord (e);
                        const auto parsed = parseChord (symbol);
                        if (! parsed || parsed->root != 11 || parsed->quality != text)
                        {
                            vmtest::fail (__FILE__, __LINE__, "symbol \"" + symbol + "\" does not survive");
                            return;
                        }
                    }
    CHECK (count == 5 * 3 * 4 * 4 * 128);
}

VM_TEST ("chord formatting follows key and notation")
{
    ChordEvent e;
    e.root = 10;
    e.quality = "maj7";
    CHECK_EQ_STR (formatChord (e), "Bbmaj7");
    const auto bMajor = makeScale (11, "Major");
    CHECK_EQ_STR (formatChord (e, &bMajor), "A#maj7");
    const auto fMajor = makeScale (5, "Major");
    CHECK_EQ_STR (formatChord (e, &fMajor), "Bbmaj7");

    CHECK_EQ_STR (formatChord (*parseChord ("Gm7"), nullptr, ChordNotation::LowercaseMinor), "g-7");
    CHECK_EQ_STR (formatChord (*parseChord ("Am7/E"), nullptr, ChordNotation::LowercaseMinor), "a-7/E");
    CHECK_EQ_STR (formatChord (*parseChord ("Dm"), nullptr, ChordNotation::LowercaseMinor), "d-");
    CHECK_EQ_STR (formatChord (*parseChord ("C"), nullptr, ChordNotation::LowercaseMinor), "C");
    CHECK_EQ_STR (formatChord (*parseChord ("A7"), nullptr, ChordNotation::LowercaseMinor), "A7");
    CHECK_EQ_STR (formatChord (*parseChord ("g-7")), "Gm7");
    CHECK_EQ_STR (formatChord (*parseChord ("C/E")), "C/E");
    CHECK_EQ_STR (formatChord (*parseChord ("f#-7b5")), "F#m7b5");

    // unknown quality text is shown as a major triad rather than garbage
    ChordEvent odd;
    odd.quality = "???";
    CHECK_EQ_STR (formatChord (odd), "C");
}

VM_TEST ("chord tones")
{
    const auto intervals = [] (const char* q) { return chordIntervals (*parseChordQuality (q)); };
    CHECK (intervals ("") == (std::vector<int> { 0, 4, 7 }));
    CHECK (intervals ("m") == (std::vector<int> { 0, 3, 7 }));
    CHECK (intervals ("maj7") == (std::vector<int> { 0, 4, 7, 11 }));
    CHECK (intervals ("m7") == (std::vector<int> { 0, 3, 7, 10 }));
    CHECK (intervals ("7") == (std::vector<int> { 0, 4, 7, 10 }));
    CHECK (intervals ("dim") == (std::vector<int> { 0, 3, 6 }));
    CHECK (intervals ("dim7") == (std::vector<int> { 0, 3, 6, 9 }));
    CHECK (intervals ("m7b5") == (std::vector<int> { 0, 3, 6, 10 }));
    CHECK (intervals ("aug") == (std::vector<int> { 0, 4, 8 }));
    CHECK (intervals ("sus2") == (std::vector<int> { 0, 2, 7 }));
    CHECK (intervals ("sus4") == (std::vector<int> { 0, 5, 7 }));
    CHECK (intervals ("5") == (std::vector<int> { 0, 7 }));
    CHECK (intervals ("6") == (std::vector<int> { 0, 4, 7, 9 }));
    CHECK (intervals ("6add9") == (std::vector<int> { 0, 4, 7, 9, 14 }));
    CHECK (intervals ("9") == (std::vector<int> { 0, 4, 7, 10, 14 }));
    CHECK (intervals ("m11") == (std::vector<int> { 0, 3, 7, 10, 14, 17 }));
    CHECK (intervals ("13") == (std::vector<int> { 0, 4, 7, 10, 14, 21 }));
    CHECK (intervals ("7b9") == (std::vector<int> { 0, 4, 7, 10, 13 }));
    CHECK (intervals ("7#11") == (std::vector<int> { 0, 4, 7, 10, 18 }));
    CHECK (intervals ("mMaj7") == (std::vector<int> { 0, 3, 7, 11 }));
    CHECK (intervals ("add9") == (std::vector<int> { 0, 4, 7, 14 }));

    CHECK (chordPitchClasses (*parseChord ("Gm7")) == (std::vector<int> { 7, 10, 2, 5 }));
    CHECK (chordPitchClasses (*parseChord ("C/E")) == (std::vector<int> { 0, 4, 7 }));
    CHECK (chordPitchClasses (*parseChord ("C/Bb")) == (std::vector<int> { 0, 4, 7, 10 }));
    CHECK (chordPitchClasses (*parseChord ("Bbmaj7")) == (std::vector<int> { 10, 2, 5, 9 }));
}

VM_TEST ("chord scales")
{
    const auto cMajor = makeScale (0, "Major");
    const auto name = [&] (const char* symbol, const Scale* key) { return keyName (chordScale (*parseChord (symbol), key)); };

    CHECK_EQ_STR (name ("Dm7", &cMajor), "C Major");      // diatonic: stays in the key
    CHECK_EQ_STR (name ("G7", &cMajor), "C Major");
    CHECK_EQ_STR (name ("D7", &cMajor), "D Mixolydian");  // secondary dominant leaves the key
    CHECK_EQ_STR (name ("Cmaj7", nullptr), "C Major");
    CHECK_EQ_STR (name ("Fmaj7#11", nullptr), "F Lydian");
    CHECK_EQ_STR (name ("Am", nullptr), "A Minor");
    CHECK_EQ_STR (name ("Am7", nullptr), "A Dorian");
    CHECK_EQ_STR (name ("AmMaj7", nullptr), "A Melodic Minor");
    CHECK_EQ_STR (name ("Bm7b5", nullptr), "B Locrian");
    CHECK_EQ_STR (name ("Bdim7", nullptr), "B Diminished (Whole-Half)");
    CHECK_EQ_STR (name ("E7b9", nullptr), "E Phrygian Dominant");
    CHECK_EQ_STR (name ("E7#9", nullptr), "E Altered");
    CHECK_EQ_STR (name ("F7#11", nullptr), "F Lydian Dominant");
    CHECK_EQ_STR (name ("Caug", nullptr), "C Whole Tone");
    CHECK_EQ_STR (name ("G7sus4", nullptr), "G Mixolydian");
    CHECK_EQ_STR (name ("D5", nullptr), "D Major Pentatonic");

    // a chord scale always contains the chord's own tones
    for (const char* symbol : { "C", "Cm", "C7", "Cmaj7", "Cm7", "Cm7b5", "Cdim7", "C7b9", "C7#11", "Caug", "CmMaj7", "Csus4", "C6", "C9", "Cm6" })
    {
        const auto chord = *parseChord (symbol);
        const auto scale = chordScale (chord, nullptr);
        for (int pc : chordPitchClasses (chord))
            if (! scaleContains (scale, pc)) vmtest::fail (__FILE__, __LINE__, std::string (symbol) + ": chord tone outside " + scale.name);
    }
}

VM_TEST ("chord lookup by beat")
{
    std::vector<ChordEvent> chords;
    chords.push_back (*parseChord ("C"));
    chords[0].startBeat = 0.0; chords[0].endBeat = 4.0;
    chords.push_back (*parseChord ("F"));
    chords[1].startBeat = 6.0; chords[1].endBeat = 8.0;
    CHECK (chordIndexAtBeat (chords, 0.0) == 0);
    CHECK (chordIndexAtBeat (chords, 3.999) == 0);
    CHECK (chordIndexAtBeat (chords, 4.0) == -1);
    CHECK (chordIndexAtBeat (chords, 7.0) == 1);
    CHECK (chordAtBeat (chords, 9.0) == nullptr);
    CHECK (chordAtBeat (chords, 6.0) == &chords[1]);
}
