// Operations on the musical context of the Document: key / scale, tuning, and the chord track.
// None of these touch notes, so results never carry a dirty range.
#pragma once
#include "Core/Edit/Chords.h"
#include "Core/Edit/EditResult.h"
#include "Core/Edit/MusicMath.h"

namespace vm::edit
{
// ---- key, scale, tuning --------------------------------------------------------------------------

/** Sets the key from a preset name (see scalePresets). Fails for unknown names. */
EditResult setKey (Document&, int tonic, std::string_view scalePresetName);
/** Sets any scale (sanitised as in makeScale). */
EditResult setScale (Document&, const Scale&);
/** Moves the tonic by semitones, keeping the scale type. */
EditResult transposeKey (Document&, int semitones);

/** Scale editor: changes one degree (index >= 1; degree 0 is the tonic) to a value in cents above the tonic,
    clamped between its neighbours. The scale's name becomes "Custom". */
EditResult setScaleDegree (Document&, int degreeIndex, float cents);
/** Adds a degree at cents above the tonic (ignored if one is already within 1 cent). result.index = its index. */
EditResult addScaleDegree (Document&, float cents);
/** Removes a degree (index >= 1). */
EditResult removeScaleDegree (Document&, int degreeIndex);

EditResult setTuning (Document&, const Tuning&);
/** Sets the tuning from a preset (see tuningPresets), keeping the current reference pitch. Fails for unknown names. */
EditResult setTuningPreset (Document&, std::string_view presetName, int rootPitchClass = 0);
/** Frequency of A4, clamped to 220..880 Hz. */
EditResult setReferencePitch (Document&, double hz);

// ---- chord track ---------------------------------------------------------------------------------
// Chords are addressed by their index in Document::chords (sorted by time). Positions are in quarter-note
// beats; convert with TempoMap / TimeGrid.h and snap with snapBeatToGrid before calling.

/** Shortest chord an operation will leave (beats). */
inline constexpr double kMinChordBeats = 1.0 / 16.0;

/** Puts a chord on [startBeat, endBeat): whatever was there is overwritten (chords reaching into the range are
    cut back, a chord spanning it is cut in two). result.index = index of the new chord. */
EditResult setChord (Document&, double startBeat, double endBeat, const ChordEvent& chord);
/** Same from a symbol; fails if the symbol cannot be parsed. */
EditResult setChord (Document&, double startBeat, double endBeat, std::string_view symbol);
/** Changes the chord at an index to a typed symbol, keeping its position. Fails if the symbol cannot be parsed. */
EditResult replaceChord (Document&, int index, std::string_view symbol);
/** Splits a chord in two at a beat inside it; both halves have the same symbol. result.index = index of the right half. */
EditResult splitChord (Document&, int index, double beat);
/** Merges chords firstIndex..lastIndex into one that has the first one's symbol and spans all of them. */
EditResult mergeChords (Document&, int firstIndex, int lastIndex);
/** Drags the start / end of a chord. A neighbour that touches it follows (it gets longer or shorter);
    otherwise the drag stops at the neighbour. No chord gets shorter than kMinChordBeats. */
EditResult moveChordStart (Document&, int index, double newBeat);
EditResult moveChordEnd (Document&, int index, double newBeat);
EditResult removeChord (Document&, int index);
EditResult clearChords (Document&);
/** Replaces the whole chord track (e.g. with detected chords): sorted, overlaps and invalid entries removed. */
EditResult replaceChords (Document&, std::vector<ChordEvent>);
/** Transposes roots and slash basses of the chords overlapping [startBeat, endBeat) (default: all). */
EditResult transposeChords (Document&, int semitones, double startBeat = -1.0e18, double endBeat = 1.0e18);
/** Transposes the key and all chords together. (Notes are transposed with movePitch.) */
EditResult transposeKeyAndChords (Document&, int semitones);
} // namespace vm::edit
