// Note operations: everything the tools do to notes of one track. Plain C++20, no JUCE.
//
// Common rules
//   * `ids` may contain ids that are not in the track; they are ignored. An empty or unknown selection
//     returns an unchanged result.
//   * Pitch and formant operations skip notes that are not NoteKind::Pitched.
//   * Values are clamped to the limits below; times are clamped so notes never overlap and never get
//     shorter than kMinNoteDuration.
//   * All operations are relative to the current state. For drags wrap them in TrackDrag (Drag.h).
//   * result.dirty covers the old and the new extent of every note whose sound changed.
#pragma once
#include "Core/Edit/EditResult.h"
#include "Core/Edit/MusicMath.h"
#include "Core/Edit/TimeGrid.h"

namespace vm::edit
{
inline constexpr float kMinPitch = 0.0f, kMaxPitch = 127.0f;       // pitch centre after edits, MIDI
inline constexpr float kMinPitchScale = -4.0f, kMaxPitchScale = 4.0f; // pitchModulation / pitchDrift
inline constexpr float kMaxFormantShift = 24.0f;                   // semitones, +/-
inline constexpr float kMinGainDb = -96.0f, kMaxGainDb = 24.0f;

// ---- pitch ---------------------------------------------------------------------------------------

struct PitchMove
{
    /** Off = fine movement: every note moves by exactly the given amount. */
    PitchSnap snap = PitchSnap::Off;
    /** With snapping: false = the group moves as a block; the anchor note lands on an allowed pitch and all
        other notes move by the same amount, keeping their offsets to it (and their individual detuning).
        true = every note lands on its own nearest allowed pitch. */
    bool snapEachNote = false;
    /** The note under the mouse. 0 or not selected = the first selected pitched note. */
    NoteId anchor = 0;
};

/** Moves the pitch centre of the notes by `semitones` (may be fractional). Marks the notes as tuned by hand. */
EditResult movePitch (const MusicContext&, Track&, const NoteIds&, double semitones, const PitchMove& = {});
/** Sets the pitch centre of every note to an absolute pitch (typed value in the inspector). Marks as tuned by hand. */
EditResult setPitch (Track&, const NoteIds&, double midiPitch);
/** Arrow keys: every note moves `steps` allowed pitches up or down (see steppedPitch). With PitchSnap::Off
    that is whole semitones, keeping the detuning. Marks as tuned by hand. */
EditResult nudgePitch (const MusicContext&, Track&, const NoteIds&, int steps, PitchSnap);

/** Amount of vibrato / fast pitch movement: 1 = as sung, 0 = flat, negative = inverted. */
EditResult setPitchModulation (Track&, const NoteIds&, float amount);
EditResult adjustPitchModulation (Track&, const NoteIds&, float delta);
/** Amount of slow pitch drift across the note: 1 = as sung, 0 = none. */
EditResult setPitchDrift (Track&, const NoteIds&, float amount);
EditResult adjustPitchDrift (Track&, const NoteIds&, float delta);
/** Formant shift in semitones. */
EditResult setFormantShift (Track&, const NoteIds&, float semitones);
EditResult adjustFormantShift (Track&, const NoteIds&, float deltaSemitones);

// ---- level ---------------------------------------------------------------------------------------

EditResult setGain (Track&, const NoteIds&, float gainDb);
EditResult adjustGain (Track&, const NoteIds&, float deltaDb);
/** Fade lengths in seconds; a fade is clamped so that fade-in plus fade-out fit in the note. */
EditResult setFadeIn (Track&, const NoteIds&, float seconds);
EditResult setFadeOut (Track&, const NoteIds&, float seconds);
EditResult setMuted (Track&, const NoteIds&, bool muted);
/** Mutes all if any selected note is audible, otherwise unmutes all. */
EditResult toggleMuted (Track&, const NoteIds&);

/** Attack speed, -1 (softer) .. +1 (harder). */
EditResult setAttackSpeed (Track&, const NoteIds&, float speed);
EditResult adjustAttackSpeed (Track&, const NoteIds&, float delta);

/** Re-classifies notes (pitched / sibilant / noise). Edit parameters are kept; pitch and formant edits simply
    do not apply while a note is unpitched. */
EditResult setNoteKind (Track&, const NoteIds&, NoteKind);

// ---- time ----------------------------------------------------------------------------------------

enum class TimeSnap
{
    Off,
    Absolute, // the anchor note's start lands on a grid line
    Relative  // the notes move by whole grid steps, keeping their offset to the grid
};

struct TimeMove
{
    TimeSnap snap = TimeSnap::Off;
    Grid grid;
    /** The note under the mouse. 0 or not selected = the earliest selected note. */
    NoteId anchor = 0;
    /** true: an unselected note joined to a moved note keeps its shared boundary, i.e. it is stretched or
        squeezed (down to its minimum length, which limits the move); the moved notes cannot pass other notes.
        false: other notes are never touched; the notes may jump over others into free space, and stop at the
        nearest obstacle if the target is occupied. */
    bool stretchNeighbours = true;
};

/** Moves notes in time by deltaSeconds; all selected notes move by the same amount. */
EditResult moveNotes (const TempoMap&, Track&, const NoteIds&, double deltaSeconds, const TimeMove& = {});

enum class NoteEdge { Start, End };

/**
    Time-stretches a range of notes by dragging one of its ends to newTime (timeline seconds). The range runs
    from the first to the last selected note and includes everything between them; the other end stays fixed
    and all boundaries inside scale proportionally. If the dragged end is joined to a neighbouring note and
    keepJoined is true, that neighbour's boundary follows (it is squeezed / stretched), so legato notes stay
    joined; otherwise the drag stops at the neighbour. For snapping pass an already snapped newTime
    (snapTimeToGrid).
*/
EditResult stretchNotes (Track&, const NoteIds&, NoteEdge, double newTime, bool keepJoined = true);
/** The same for one note: drags the note's start or end. */
EditResult moveNoteEdge (Track&, NoteId, NoteEdge, double newTime, bool keepJoined = true);

/** Adds a time handle at a timeline time inside the note. Adding a handle does not change the sound (no dirty
    range). result.index is the handle's index in note.timeHandles. Fails closer than kMinHandleGap to an end
    or to another handle. */
EditResult addTimeHandle (Track&, NoteId, double timelineTime);
/** Moves a handle to a new timeline time: the audio before it is squeezed and the audio after it stretched,
    or vice versa. Clamped between the neighbouring handles / note ends. */
EditResult moveTimeHandle (Track&, NoteId, int handleIndex, double newTimelineTime);
EditResult removeTimeHandle (Track&, NoteId, int handleIndex);
EditResult clearTimeHandles (Track&, const NoteIds&);
/** Index of the handle nearest to a timeline time within tolerance seconds, or -1. */
int timeHandleAt (const Note&, double timelineTime, double toleranceSeconds);

// ---- structure -----------------------------------------------------------------------------------

/** Splits a note at a timeline time. The left part keeps the id, the right part gets a new one
    (result.created). Both keep the edit parameters, and the sound does not change. Fails if a part would be
    shorter than kMinNoteDuration. Detected values are refreshed with measureNote when the track has audio. */
EditResult splitNote (Document&, TrackId, NoteId, double timelineTime);

/** Merges each run of selected notes that are neighbours in the track into one note (the first keeps its id
    and edit parameters; the others are in result.removed). Two notes can be merged if the second continues
    the source audio where the first ends, or lies later in it with a pause between them on the timeline as
    well (the pause is kept as it is); differently stretched parts keep their timing through time handles at
    the former boundary. Pairs that cannot be merged (notes moved out of their source order) are left alone. */
EditResult mergeNotes (Track&, const NoteIds&);
/** True if mergeNotes would join these two notes (left must directly precede right). */
bool canMerge (const Track&, NoteId left, NoteId right);

/** Moves the separation between a note and the note joined to its right to a timeline time: the audio
    between the old and the new position changes owner, nothing moves in time and the sound does not change
    apart from the per-note parameters now applying to different audio. Requires the two notes to be joined
    and to be consecutive pieces of the source audio. */
EditResult moveSeparation (Track&, NoteId leftNote, double newTimelineTime);

EditResult deleteNotes (Track&, const NoteIds&); // also records the audio in Track::removedSource so it stays silent

/** Empties a stretch of the timeline: notes inside are removed, notes reaching into it are cut back, a note
    spanning it is cut in two (result.created has the new right part). */
EditResult clearRange (Document&, TrackId, double startTime, double endTime);

// ---- reset ---------------------------------------------------------------------------------------

/** Bit flags for resetEdits: what to put back to "as analysed". */
namespace Reset
{
    enum : unsigned
    {
        PitchCenter = 1u << 0,     // pitchShift = 0 (also clears pitchEditedByHand)
        PitchModulation = 1u << 1, // pitchModulation = 1
        PitchDrift = 1u << 2,      // pitchDrift = 1
        Formants = 1u << 3,        // formantShift = 0
        Gain = 1u << 4,            // gainDb = 0
        Fades = 1u << 5,           // fadeIn = fadeOut = 0
        Mute = 1u << 6,            // muted = false
        Timing = 1u << 7,          // start / end back to the source position (track offset applied)
        TimeHandles = 1u << 8,     // remove time handles
        AttackSpeed = 1u << 9,     // attackSpeed = 0

        Pitch = PitchCenter | PitchModulation | PitchDrift,
        Level = Gain | Fades | Mute,
        Time = Timing | TimeHandles | AttackSpeed,
        All = Pitch | Formants | Level | Time
    };
}

/** Resets the given edit categories of the notes. A note whose original position is occupied by another note
    (one that is not being reset as well) keeps its current timing. Splits and merges are not undone. */
EditResult resetEdits (Track&, const NoteIds&, unsigned what = Reset::All);
} // namespace vm::edit
