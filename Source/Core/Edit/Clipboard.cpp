#include "Core/Edit/Clipboard.h"
#include "Core/Edit/Detail.h"
#include "Core/Edit/NoteOps.h"

namespace vm::edit
{
Clipboard copyNotes (const Track& t, const NoteIds& ids)
{
    Clipboard c;
    for (auto i : detail::indicesOf (t, ids)) c.notes.push_back (t.notes[i]);
    if (c.notes.empty()) return c;
    c.start = c.notes.front().start;
    c.end = c.notes.front().end;
    for (const auto& n : c.notes) c.end = std::max (c.end, n.end);
    c.audio = t.audio;
    c.pitch = t.pitch;
    c.sourceTrack = t.id;
    c.sourceOffset = t.offset;
    return c;
}

EditResult cutNotes (Track& t, const NoteIds& ids, Clipboard& clipboard)
{
    auto copy = copyNotes (t, ids);
    if (copy.empty()) return {};
    clipboard = std::move (copy);
    return deleteNotes (t, ids);
}

bool canPaste (const Document& doc, TrackId target, const Clipboard& c)
{
    const auto* t = doc.findTrack (target);
    if (t == nullptr || c.empty()) return false;
    return t->audio == c.audio || (t->audio == nullptr && t->notes.empty());
}

EditResult pasteNotes (Document& doc, TrackId target, const Clipboard& c, double time)
{
    if (c.empty()) return EditResult::failed ("the clipboard is empty");
    if (doc.findTrack (target) == nullptr) return EditResult::failed ("no such track");
    if (! canPaste (doc, target, c)) return EditResult::failed ("these notes belong to another track's audio");
    if (! std::isfinite (time)) return EditResult::failed ("invalid time");

    const double delta = time - c.start;
    EditResult r = clearRange (doc, target, time, time + c.duration());
    auto* t = doc.findTrack (target);
    if (t->audio != c.audio)
    {
        t->audio = c.audio;
        t->pitch = c.pitch;
        t->offset = c.sourceOffset;
    }

    double lastEnd = time;
    for (Note n : c.notes)
    {
        n.id = doc.newId();
        detail::setSpan (n, std::max (n.start + delta, lastEnd), n.end + delta);
        lastEnd = n.end;
        r.created.push_back (n.id);
        r.markDirty (target, n.start, n.end);
        t->notes.push_back (std::move (n));
    }
    detail::sortNotes (*t);
    return r;
}
} // namespace vm::edit
