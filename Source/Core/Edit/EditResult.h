// Result type and shared constants of all edit operations. Plain C++20, no JUCE.
//
// HOW TO USE THE EDIT LAYER (for UI and engine code)
//   * Every user action is a free function in namespace vm::edit that mutates a Track or the Document and
//     returns an EditResult. The functions keep the model's invariants (notes sorted by start, no overlap
//     within a track, valid time handles, stable ids) whatever arguments they are given: out-of-range
//     values are clamped, unknown ids are ignored, impossible requests return an unchanged result.
//   * The engine wraps a call in an undo step when result.changed is true and re-renders result.dirty.
//   * Mouse drags: operations are relative to the current state. To apply a drag as an absolute change
//     from the state at mouse-down, use TrackDrag / DocumentDrag (Drag.h): they restore the saved state
//     before every call, so calling them 100 times per second with the current mouse delta is exact.
#pragma once
#include "Core/Model/Types.h"
#include <string>
#include <vector>

namespace vm::edit
{
using NoteIds = std::vector<NoteId>;

/** Shortest timeline duration an operation will leave a note with (seconds). */
inline constexpr double kMinNoteDuration = 0.005;
/** Two notes whose gap on the timeline is at most this are "joined" (legato): they share a boundary. */
inline constexpr double kJoinTolerance = 1.0e-6;
/** Minimum distance between time handles, and between a handle and the note's ends (seconds, both in source and timeline). */
inline constexpr double kMinHandleGap = 0.001;
/** A neighbour that is squeezed by another note's movement is never made shorter than srcDuration / kMaxCompression. */
inline constexpr double kMaxCompression = 8.0;

/** A stretch of one track's timeline whose audio must be rendered again. */
struct DirtyRange
{
    TrackId track = 0;
    double start = 0.0; // seconds, timeline
    double end = 0.0;
};

/**
    What an edit operation did.
      changed  - false means the model is exactly as before (nothing to undo, nothing to render).
      dirty    - at most one range per track: the timeline region whose rendered audio is stale. Empty for
                 changes that do not affect note audio (key, chords, tempo with notes kept, track gain / pan ...).
      created  - ids of notes created by the operation (split, paste, ...), in timeline order.
      removed  - ids of notes that no longer exist (delete, merge, cut, paste-over, ...).
      index    - operation specific (documented per function), -1 otherwise.
      failure  - when changed is false and the request was impossible, a short English reason for logs /
                 status lines (static string); nullptr otherwise.
*/
struct EditResult
{
    bool changed = false;
    std::vector<DirtyRange> dirty;
    NoteIds created;
    NoteIds removed;
    int index = -1;
    const char* failure = nullptr;

    explicit operator bool() const { return changed; }

    /** Sets changed and extends the dirty range of the track. */
    void markDirty (TrackId track, double start, double end);
    /** Folds another result into this one (for composing operations into one undo step). */
    void merge (const EditResult& other);
    /** The dirty range of a track, or nullptr. */
    const DirtyRange* dirtyFor (TrackId track) const;

    static EditResult failed (const char* reason)
    {
        EditResult r;
        r.failure = reason;
        return r;
    }
};
} // namespace vm::edit
