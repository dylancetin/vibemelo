// Invariant checks of the model. Used by the tests; cheap enough for debug assertions in the engine.
#pragma once
#include "Core/Model/Types.h"
#include <string>

namespace vm::edit
{
/** Each function returns an empty string if everything is consistent, otherwise a description of the first problem.

    Note:     finite values, end > start, srcEnd > srcStart, fades >= 0 and not longer than the note, time
              handles strictly increasing in source and timeline time and strictly inside the note.
    Track:    every note valid, notes sorted by start, no two notes overlap.
    Document: every track valid, track and note ids unique, non-zero and below nextId, tempo events sorted with
              the first at beat 0 and positive bpm, signatures sorted with the first at bar 0, chords sorted and
              non-overlapping with roots 0..11, scale with a first degree of 0 and ascending degrees below 1200. */
std::string validateNote (const Note&);
std::string validateTrack (const Track&);
std::string validateDocument (const Document&);
} // namespace vm::edit
