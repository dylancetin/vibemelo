// Snapshots and drag helpers: apply a mouse drag as an absolute change from the state at mouse-down.
#pragma once
#include "Core/Edit/EditResult.h"
#include <utility>

namespace vm::edit
{
/** True if two notes are identical in every field (id, slice, detected values, all edits, handles). */
bool notesEqual (const Note&, const Note&);

/** Finds the timeline range covering every note that differs between two note lists (matched by id; a note
    present in only one list counts). Returns false if the lists are identical. */
bool diffRange (const std::vector<Note>& before, const std::vector<Note>& after, double& start, double& end);

/** Copy of a track's notes. Cheap enough to take at every mouse-down. */
struct TrackSnapshot
{
    TrackId track = 0;
    std::vector<Note> notes;
};

TrackSnapshot takeSnapshot (const Track&);
/** Puts the notes back. dirty covers the notes that differed. */
EditResult restoreSnapshot (Track&, const TrackSnapshot&);

/**
    Drag of notes of one track.

        // mouse down
        edit::TrackDrag drag (track);
        // every mouse move: 'delta' is measured from the mouse-down position
        auto r = drag.apply (track, [&] (Track& t) { return edit::movePitch (doc, t, ids, delta, opts); });
        // r.dirty covers what changed since the previous apply() - re-render that
        // mouse up: commit one undo step if drag.modified (track); Escape: drag.cancel (track)

    apply() first restores the notes saved at construction, then runs the operation, so the operation always
    sees the state at mouse-down and repeated calls give the same result as one call with the final value.
    The returned dirty range also covers the region touched by the previous apply() (it went back to the
    saved state), and changed is true whenever the notes differ from what they were after the previous call.
*/
class TrackDrag
{
public:
    explicit TrackDrag (const Track& track) : snapshot (takeSnapshot (track)) {}

    template <typename Op>
    EditResult apply (Track& track, Op&& op)
    {
        track.notes = snapshot.notes;
        return finish (track, op (track));
    }

    /** Restores the state at construction. */
    EditResult cancel (Track& track)
    {
        return apply (track, [] (Track&) { return EditResult {}; });
    }

    /** True if the track's notes currently differ from the state at construction. */
    bool modified (const Track& track) const;
    const TrackSnapshot& original() const { return snapshot; }

private:
    EditResult finish (Track&, EditResult);

    TrackSnapshot snapshot;
    bool hasPrevious = false;
    double previousStart = 0.0, previousEnd = 0.0;
};

/**
    Drag of anything in the document: notes of all tracks, tempo map, key, tuning and chords (not the track
    list itself: do not add or remove tracks inside a drag). Same contract as TrackDrag, the operation gets
    the Document. Use it for tempo and chord-boundary drags and for note drags across tracks.
*/
class DocumentDrag
{
public:
    explicit DocumentDrag (const Document&);

    template <typename Op>
    EditResult apply (Document& doc, Op&& op)
    {
        restore (doc);
        return finish (doc, op (doc));
    }

    EditResult cancel (Document& doc)
    {
        return apply (doc, [] (Document&) { return EditResult {}; });
    }

    bool modified (const Document&) const;

private:
    struct Previous
    {
        TrackId track = 0;
        double start = 0.0, end = 0.0;
    };

    void restore (Document&) const;
    bool contextDiffers (const Document&) const;
    EditResult finish (Document&, EditResult);

    std::vector<TrackSnapshot> tracks;
    TempoMap tempo;
    Scale scale;
    Tuning tuning;
    std::vector<ChordEvent> chords;
    std::vector<Previous> previous;
    bool previousContext = false;
};
} // namespace vm::edit
