// Music math: note names, cents, scales, tunings, pitch snapping. Plain C++20, no JUCE.
//
// Pitches are fractional MIDI note numbers on the absolute scale of the model (69.0 = 440 Hz, always;
// see vm::midiToHz). A Tuning does not change what a number means, it changes where the allowed pitches
// are: with a reference of 432 Hz the note A4 sits at 68.68, in a just intonation E sits 14 cents below
// the equal-tempered E. All snapping in this file honours that.
#pragma once
#include "Core/Model/Types.h"
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace vm::edit
{
// ---- names ---------------------------------------------------------------------------------------

enum class Accidentals { Sharps, Flats };

/** x mod 12 in 0..11 for any integer. */
int wrapPitchClass (int value);
/** Pitch class (0 = C) of the semitone nearest to a pitch. */
int pitchClassOf (double midi);
/** Octave number of a MIDI note: 60 -> 4 (middle C = C4), 69 -> 4, 59 -> 3. */
int octaveOf (int midiNote);

/** "C", "C#" / "Db", ... (ASCII accidentals; the UI may substitute ♯ ♭ when drawing). */
std::string pitchClassName (int pitchClass, Accidentals);

/** Whether a key is conventionally written with sharps or flats (F major, D minor -> flats; G major, E minor -> sharps). */
Accidentals accidentalsForKey (const Scale& key);

/**
    Names of the 12 pitch classes as they should be written in a key. For seven-note scales the scale's own
    notes are spelled diatonically, one letter each (D harmonic minor: D E F G A Bb C#; F# major has E#);
    the remaining pitch classes, and all pitch classes of other scales, follow the key's sharp / flat habit.
*/
std::array<std::string, 12> pitchClassNames (const Scale& key);
std::string pitchClassName (int pitchClass, const Scale& key);

/** "A4", "Bb3", "F#5" for a MIDI note number in a key. */
std::string noteName (int midiNote, const Scale& key);
/** Same without a key: sharps or flats as given. */
std::string noteName (int midiNote, Accidentals = Accidentals::Sharps);

/** "D Minor", "F# Dorian": tonic (spelled for the key) and scale name. */
std::string keyName (const Scale&);

/** "+9 ct", "-23 ct", "0 ct" (rounded to whole cents). */
std::string formatCents (double cents);

/** What the pitch read-out shows for a pitch: the nearest note of the tuning and the deviation from it. */
struct PitchReadout
{
    int midiNote = 0;   // nearest note (integer MIDI number of the tuned semitone)
    double cents = 0.0; // deviation of the pitch from that note in the tuning, -50..+50 (roughly, in unequal tunings)
    std::string name;   // "E3"
    double hz = 0.0;    // frequency of the pitch itself
};
PitchReadout describePitch (double midi, const Scale& key, const Tuning&);

// ---- scales --------------------------------------------------------------------------------------

struct ScalePreset
{
    std::string name;
    std::vector<float> degreeCents; // cents above the tonic, first is 0
};

/** Major, Minor, Harmonic Minor, Melodic Minor, Dorian, Phrygian, Lydian, Mixolydian, Locrian, Major Pentatonic,
    Minor Pentatonic, Blues, Major Blues, Whole Tone, Chromatic, Diminished (Whole-Half), Diminished (Half-Whole),
    Harmonic Major, Phrygian Dominant, Hungarian Minor, Double Harmonic, Lydian Dominant, Altered, Bebop Dominant.
    In menu order. */
const std::vector<ScalePreset>& scalePresets();
/** Case-insensitive lookup; also knows "Ionian", "Aeolian", "Natural Minor". nullptr if unknown. */
const ScalePreset* findScalePreset (std::string_view name);

/** A preset scale on a tonic (any integer, wrapped to 0..11). Unknown names give Major. */
Scale makeScale (int tonic, std::string_view presetName);
/** A custom scale. Degrees are wrapped into 0..1200, sorted, de-duplicated, and 0 is added if missing. */
Scale makeScale (int tonic, std::string name, std::vector<float> degreeCents);

/** Pitch classes of the scale's degrees (rounded to the nearest semitone), in degree order, no duplicates. */
std::vector<int> scalePitchClasses (const Scale&);
bool scaleContains (const Scale&, int pitchClass);
/** True if the scale has a minor third and no major third above its tonic. */
bool isMinorLike (const Scale&);
/** Relative key: Major <-> Minor (tonic moved by a minor third). Other scales are returned unchanged. */
Scale relativeKey (const Scale&);

// ---- tunings -------------------------------------------------------------------------------------

struct TuningPreset
{
    std::string name;
    std::array<double, 12> centsFromRoot; // cents of each chromatic step above the tuning's root
};

/** Equal Temperament, Just Intonation (5-limit), Pythagorean, Quarter-Comma Meantone, Werckmeister III,
    Kirnberger III, Vallotti. */
const std::vector<TuningPreset>& tuningPresets();
const TuningPreset* findTuningPreset (std::string_view name);

/**
    Builds a Tuning from a preset. rootPitchClass is the note the unequal intervals are built on (the key
    note for just intonation; historically C for the temperaments). The offsets are normalised so that A
    stays exactly at referenceHz. Unknown names give equal temperament.
*/
Tuning makeTuning (std::string_view presetName, int rootPitchClass = 0, double referenceHz = 440.0);

/** Semitones by which the whole tuning is shifted because of its reference pitch: 12 * log2 (referenceHz / 440). */
double referenceShift (const Tuning&);
/** Pitch (absolute fractional MIDI) at which a MIDI note sounds in the tuning. 69 -> 69.0 at 440 Hz. */
double tunedPitch (const Tuning&, int midiNote);
double tunedHz (const Tuning&, int midiNote);
/** The MIDI note whose tuned pitch is nearest to a pitch. */
int nearestTunedNote (const Tuning&, double midi);

// ---- snapping ------------------------------------------------------------------------------------

enum class PitchSnap
{
    Off,        // no snapping
    Semitone,   // the 12 notes of the tuning
    Scale,      // the notes of the document's key / scale
    ChordTones, // the tones of the chord sounding at that time (falls back to Scale where there is no chord)
    ChordScale  // the scale implied by that chord, see chordScale() (falls back to Scale where there is no chord)
};

/**
    The musical context operations need: key, tuning, chords and tempo map. Holds references; build it on the
    stack from the Document for each call (a Document converts implicitly: movePitch (doc, track, ...)).
*/
struct MusicContext
{
    const Scale& scale;
    const Tuning& tuning;
    const std::vector<ChordEvent>& chords;
    const TempoMap& tempo;

    MusicContext (const Document& doc) : scale (doc.scale), tuning (doc.tuning), chords (doc.chords), tempo (doc.tempo) {}
    MusicContext (const Scale& s, const Tuning& t, const std::vector<ChordEvent>& c, const TempoMap& m)
        : scale (s), tuning (t), chords (c), tempo (m) {}
};

/**
    The allowed pitches of one octave under a snap mode at a timeline time, as semitones above a C of the
    tuning (ascending, each in [0, 12)). The allowed pitches are 12 * k + target + referenceShift (tuning) for
    every integer k. Empty for PitchSnap::Off. timeSeconds only matters for the chord modes.
*/
std::vector<double> snapTargets (const MusicContext&, PitchSnap, double timeSeconds = 0.0);

/** The allowed pitch nearest to midi (the lower one on an exact tie). Returns midi unchanged for Off. */
double snapPitch (const MusicContext&, double midi, PitchSnap, double timeSeconds = 0.0);

/**
    The pitch `steps` allowed pitches above (steps > 0) or below (steps < 0) midi: a pitch between two allowed
    pitches first moves onto the next one in that direction. For Off it is midi + steps semitones (the
    deviation from the grid is kept). Used for arrow-key nudging.
*/
double steppedPitch (const MusicContext&, double midi, int steps, PitchSnap, double timeSeconds = 0.0);

/** All allowed pitches in [lowMidi, highMidi], ascending: the rows the editor highlights for a snap mode. */
std::vector<double> allowedPitches (const MusicContext&, PitchSnap, double lowMidi, double highMidi, double timeSeconds = 0.0);
} // namespace vm::edit
