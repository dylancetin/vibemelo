// Selection helpers: pure queries that return note ids. The UI owns the selection; these compute it.
#pragma once
#include "Core/Edit/EditResult.h"

namespace vm::edit
{
/** All notes of the track, in time order. */
NoteIds allNotes (const Track&);
/** Notes that overlap [startTime, endTime) on the timeline. */
NoteIds notesInTimeRange (const Track&, double startTime, double endTime);
/** Rubber band: notes overlapping the time range whose pitch centre (after edits) lies in [lowPitch, highPitch].
    Unpitched notes are included when includeUnpitched is true (they have no vertical position of their own). */
NoteIds notesInRect (const Track&, double startTime, double endTime, double lowPitch, double highPitch, bool includeUnpitched = false);
/** Every pitched note whose pitch centre rounds to the same semitone as one of the seed notes ("same notes"). */
NoteIds notesWithSamePitch (const Track&, const NoteIds& seeds);
/** Every pitched note with the same pitch class as one of the seed notes ("same notes in all octaves"). */
NoteIds notesWithSamePitchClass (const Track&, const NoteIds& seeds);
NoteIds notesOfKind (const Track&, NoteKind);
/** Notes with any edit (Note::isEdited with the track's offset). */
NoteIds editedNotes (const Track&);
/** All notes that are not in ids. */
NoteIds invertSelection (const Track&, const NoteIds& ids);
/** Shift-click: all notes from a to b inclusive, whichever comes first. Empty if either is unknown. */
NoteIds notesBetween (const Track&, NoteId a, NoteId b);
/** The ids that exist in the track, in time order, without duplicates. */
NoteIds sortedByTime (const Track&, const NoteIds& ids);

/** The note after / before a note in time; 0 if there is none or the id is unknown. */
NoteId nextNote (const Track&, NoteId);
NoteId previousNote (const Track&, NoteId);
/** The note sounding at a timeline time (start <= t < end), 0 if none. */
NoteId noteAtTime (const Track&, double timelineTime);
/** The first note starting at or after a time, 0 if none. */
NoteId firstNoteFrom (const Track&, double timelineTime);

/** Timeline extent of a selection. False if no id matches. */
bool selectionBounds (const Track&, const NoteIds& ids, double& startTime, double& endTime);
} // namespace vm::edit
