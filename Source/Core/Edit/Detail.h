// Internal helpers shared by the edit operation sources. Not part of the public API.
#pragma once
#include "Core/Edit/EditResult.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace vm::edit::detail
{
/** Indices (ascending, unique) of the notes with the given ids. Unknown ids are skipped. */
std::vector<std::size_t> indicesOf (const Track&, const NoteIds&);
/** One flag per note of the track: is it in ids? */
std::vector<char> selectionMask (const Track&, const NoteIds&);

inline bool joined (const Note& a, const Note& b) { return std::abs (b.start - a.end) <= kJoinTolerance; }
inline bool srcContiguous (const Note& a, const Note& b) { return std::abs (b.srcStart - a.srcEnd) <= kJoinTolerance; }

/** Shortest duration a squeeze may leave this note with (never more than its current duration). */
double floorDuration (const Note&);

/** Moves / stretches a note to [newStart, newEnd); time handles keep their relative position. */
void setSpan (Note&, double newStart, double newEnd);
/** Drops handles that are not strictly increasing / strictly inside the note. */
void sanitiseHandles (Note&);
void clampFades (Note&);
void sortNotes (Track&);
/** Refreshes detected values from the track's audio (no-op if the track has no audio or analysis). */
void remeasure (const Track&, Note&);

/** Cuts the note so that it ends / starts at timeline time t (strictly inside the note); the kept part sounds as before. */
void trimEnd (Note&, double t);
void trimStart (Note&, double t);

inline void markNote (EditResult& r, const Track& t, const Note& n) { r.markDirty (t.id, n.start, n.end); }

template <typename T>
bool assign (T& target, T value)
{
    if (target == value) return false;
    target = value;
    return true;
}
} // namespace vm::edit::detail
