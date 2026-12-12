// Copy, cut and paste of notes.
#pragma once
#include "Core/Edit/EditResult.h"

namespace vm::edit
{
/**
    Copied notes, a plain value (keep it wherever the application keeps its clipboard).
    A note is a slice of its track's source audio, so the clipboard remembers which audio the notes belong
    to. Pasting is possible into a track that uses the same audio (the track the notes came from, or a
    duplicate of it), or into an empty track without audio, which then takes over that audio and analysis.
*/
struct Clipboard
{
    std::vector<Note> notes; // in time order, at their original timeline positions, with their original ids
    double start = 0.0;      // timeline extent of the copied notes
    double end = 0.0;
    std::shared_ptr<const AudioData> audio;
    std::shared_ptr<const PitchTrack> pitch;
    TrackId sourceTrack = 0;
    double sourceOffset = 0.0; // Track::offset of the source track

    bool empty() const { return notes.empty(); }
    double duration() const { return end - start; }
};

Clipboard copyNotes (const Track&, const NoteIds&);
/** Copies the notes into clipboard, then deletes them. */
EditResult cutNotes (Track&, const NoteIds&, Clipboard& clipboard);

/** See Clipboard. */
bool canPaste (const Document&, TrackId target, const Clipboard&);

/**
    Pastes the clipboard so that its first note starts at `time` (pass a grid-snapped time for snapping); the
    notes keep their spacing and all their edits and get new ids (result.created, in time order). Whatever
    was in [time, time + clipboard.duration()) on the target track is cleared first, as with clearRange
    (result.removed / created also list those effects). Fails with result.failure if canPaste is false.
*/
EditResult pasteNotes (Document&, TrackId target, const Clipboard&, double time);
} // namespace vm::edit
