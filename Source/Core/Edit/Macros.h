// Macros: one-shot corrections over a set of notes (the dialogs with a few sliders).
//
// Like all operations they act on the current state. A dialog with live sliders should hold a TrackDrag
// (Drag.h) from the moment it opens and call drag.apply (track, [&] (Track& t) { return correctPitch (...); })
// whenever a slider moves: the result is then always "these settings applied to the notes as they were when
// the dialog opened", and Cancel is drag.cancel().
#pragma once
#include "Core/Edit/EditResult.h"
#include "Core/Edit/MusicMath.h"
#include "Core/Edit/TimeGrid.h"

namespace vm::edit
{
// ---- pitch ---------------------------------------------------------------------------------------

struct CorrectPitchOptions
{
    /** 0..100: how far each note's pitch centre is pulled toward the nearest allowed pitch. */
    float centerPercent = 100.0f;
    /** 0..100: how much of each note's pitch drift is removed (pitchDrift is multiplied by 1 - percent/100). */
    float driftPercent = 0.0f;
    /** What "allowed" means: Semitone (chromatic), Scale (the key), ChordTones or ChordScale (the chord sounding
        at the note's start). Off is treated as Semitone. */
    PitchSnap snap = PitchSnap::Semitone;
    /** false: notes whose pitch the user set by hand (Note::pitchEditedByHand) are left alone entirely. */
    bool includeHandEdited = false;
};

/** Corrects intonation of the pitched notes in ids. Does not mark notes as tuned by hand.
    result.index is the number of notes skipped because they were tuned by hand (for a hint in the dialog). */
EditResult correctPitch (const MusicContext&, Track&, const NoteIds&, const CorrectPitchOptions&);

// ---- time ----------------------------------------------------------------------------------------

struct QuantizeOptions
{
    Grid grid;
    /** 0..100: how far note starts are pulled toward the grid. */
    float percent = 100.0f;
};

/**
    Quantizes timing. The start of every selected pitched note is pulled toward its nearest grid line.
    Everything else follows like a rubber sheet pinned at those starts:
      * joined notes stay joined: the end of a note moves with the start of the note that follows it;
      * selected unpitched notes (sibilants, breaths) are not quantized themselves, they travel with the
        pitched note they lead into (or, failing that, the one they follow);
      * a selected note with free space after it keeps its length;
      * unselected notes keep their start; one that is joined to a selected note is stretched or squeezed at
        that boundary only.
    Notes never overlap, never swap order and are never squeezed below a quarter of their length (nor below
    their minimum duration), so a note may stop short of its grid line when there is no room.
*/
EditResult quantizeTime (const TempoMap&, Track&, const NoteIds&, const QuantizeOptions&);

// ---- level ---------------------------------------------------------------------------------------

struct LevelingOptions
{
    float quietUpPercent = 0.0f;  // 0..100: quiet notes are raised this far toward the typical level
    float loudDownPercent = 0.0f; // 0..100: loud notes are lowered this far toward the typical level
};

/** Evens out note levels. The typical level is the median level (detectedRms plus the note's current gain) of
    the pitched, unmuted notes in ids; each of those notes then moves toward it by the given percentage via
    its gainDb. Unpitched notes are not touched (see setSibilantBalance). */
EditResult levelNotes (Track&, const NoteIds&, const LevelingOptions&);
/** The level leveling aims at for these notes, in dB; false if there is no usable note. */
bool typicalLevelDb (const Track&, const NoteIds&, double& levelDb);

/** Level of the sibilant notes in ids relative to the rest: amount -1 .. +1. 0 = as recorded, -1 = silent,
    in between the linear gain is 1 + amount; positive values boost by up to +12 dB. Sets gainDb of the
    NoteKind::Sibilant notes absolutely (calling it again with another amount replaces the first). */
EditResult setSibilantBalance (Track&, const NoteIds&, float amount);
} // namespace vm::edit
