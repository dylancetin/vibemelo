// Chord symbols: parsing, formatting, chord tones, the scale a chord implies. Plain C++20, no JUCE.
#pragma once
#include "Core/Model/Types.h"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vm::edit
{
/**
    Structured form of a chord quality. ChordEvent::quality stores the canonical text of one of these
    (see formatChordQuality); parseChordQuality turns any accepted spelling into the structure.
*/
struct ChordSpec
{
    enum class Third { None, Minor, Major, Sus2, Sus4 }; // None = power chord / "no3"
    enum class Fifth { Perfect, Diminished, Augmented };
    enum class Seventh { None, Minor, Major, Diminished };

    Third third = Third::Major;
    Fifth fifth = Fifth::Perfect;
    Seventh seventh = Seventh::None;
    bool sixth = false;
    int extension = 0; // 0, 9, 11 or 13: highest stacked extension above a seventh ("9", "maj13", "m11")
    bool flat9 = false, sharp9 = false, sharp11 = false, flat13 = false;
    bool add9 = false, add11 = false;

    bool operator== (const ChordSpec&) const = default;
};

/**
    Parses the part of a chord symbol after the root, e.g. "m7", "-7", "maj7", "M9", "dim", "o7", "ø", "m7b5",
    "aug", "+", "sus", "sus2", "7sus4", "6", "6/9", "5", "add9", "7b9", "7#11", "mMaj7", "m(maj7)", "no3".
    Unicode ♯ ♭ ø Δ ° are accepted. Returns nullopt if the text is not a chord quality.
    minorByDefault is for symbols written with a lower-case root ("g7" = G minor seventh).
*/
std::optional<ChordSpec> parseChordQuality (std::string_view text, bool minorByDefault = false);

/** Canonical text: "", "m", "7", "m7", "maj7", "mMaj7", "dim", "dim7", "m7b5", "aug", "aug7", "sus2", "sus4",
    "7sus4", "6", "m6", "6add9", "5", "9", "m9", "maj9", "11", "13", "add9", "7b9", "7#9", "maj7#11", ...
    parseChordQuality (formatChordQuality (s)) == s for every spec the parser can produce. */
std::string formatChordQuality (const ChordSpec&);

/** The spec of a chord event's quality text; a major triad if the text cannot be parsed. */
ChordSpec chordSpecOf (const ChordEvent&);

/**
    Parses a whole symbol: root (A-G, optional # / b, lower case = minor), quality, optional slash bass.
    Accepts "Gm7", "g-7", "C/E", "Eø", "Bbmaj7", "Asus4", "F#m7b5", "a-7/E", "C6/9", "D5", ...
    The result has root, canonical quality and bass set; startBeat / endBeat are 0. nullopt if not a chord.
*/
std::optional<ChordEvent> parseChord (std::string_view symbol);

enum class ChordNotation
{
    Standard,       // "Gm7", "A7", "C/E"
    LowercaseMinor  // minor chords with a lower-case root and a dash: "g-7", "d-", "a-7/E"
};

/** Text of a chord. Root and bass are spelled for the key if one is given ("Bb" in F major, "A#" in B major),
    otherwise with the usual chord-chart spellings (Db, Eb, F#, Ab, Bb). Round trips through parseChord. */
std::string formatChord (const ChordEvent&, const Scale* key = nullptr, ChordNotation = ChordNotation::Standard);

/** Semitones above the root of every chord tone, ascending, root (0) first; extensions are above the octave
    (9th = 14, 11th = 17, 13th = 21). */
std::vector<int> chordIntervals (const ChordSpec&);

/** Pitch classes (0..11) sounding in the chord: root first, then the other tones in stacking order, then a
    slash bass if it is not already a chord tone. No duplicates. */
std::vector<int> chordPitchClasses (const ChordEvent&);

/**
    The scale to play over a chord ("chord scale"), rooted on the chord's root.
    If a key is given and all chord tones belong to it, the key's own scale is returned unchanged (a diatonic
    chord does not leave the key). Otherwise by quality: major / 6 / maj7 -> Major (maj7#11 -> Lydian),
    m -> Minor, m6 / m7 / m9 -> Dorian, mMaj7 -> Melodic Minor, 7 / sus -> Mixolydian, 7#11 -> Lydian Dominant,
    7b9 -> Phrygian Dominant, 7#9 / 7b13 -> Altered, aug -> Whole Tone, m7b5 -> Locrian,
    dim / dim7 -> Diminished (Whole-Half), 5 -> Major Pentatonic.
*/
Scale chordScale (const ChordEvent&, const Scale* key = nullptr);

/** The chord covering a beat position (startBeat <= beat < endBeat), or nullptr. */
const ChordEvent* chordAtBeat (const std::vector<ChordEvent>&, double beat);
/** Index of that chord, or -1. */
int chordIndexAtBeat (const std::vector<ChordEvent>&, double beat);
} // namespace vm::edit
