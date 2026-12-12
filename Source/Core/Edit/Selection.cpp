#include "Core/Edit/Selection.h"
#include "Core/Edit/Detail.h"
#include <set>

namespace vm::edit
{
namespace
{
    template <typename Pred>
    NoteIds collect (const Track& t, Pred&& pred)
    {
        NoteIds out;
        for (const auto& n : t.notes)
            if (pred (n)) out.push_back (n.id);
        return out;
    }

    int indexOf (const Track& t, NoteId id)
    {
        for (std::size_t i = 0; i < t.notes.size(); ++i)
            if (t.notes[i].id == id) return int (i);
        return -1;
    }

    NoteIds samePitch (const Track& t, const NoteIds& seeds, int modulo)
    {
        const auto key = [modulo] (const Note& n) {
            const long semitone = std::lround (n.pitch());
            return modulo > 0 ? ((semitone % modulo) + modulo) % modulo : semitone;
        };
        std::set<long> wanted;
        for (auto i : detail::indicesOf (t, seeds))
            if (t.notes[i].kind == NoteKind::Pitched) wanted.insert (key (t.notes[i]));
        return collect (t, [&] (const Note& n) { return n.kind == NoteKind::Pitched && wanted.count (key (n)) != 0; });
    }
}

NoteIds allNotes (const Track& t) { return collect (t, [] (const Note&) { return true; }); }

NoteIds notesInTimeRange (const Track& t, double a, double b)
{
    return collect (t, [&] (const Note& n) { return n.end > a && n.start < b; });
}

NoteIds notesInRect (const Track& t, double a, double b, double low, double high, bool includeUnpitched)
{
    if (low > high) std::swap (low, high);
    return collect (t, [&] (const Note& n) {
        if (! (n.end > a && n.start < b)) return false;
        if (n.kind != NoteKind::Pitched) return includeUnpitched;
        return double (n.pitch()) >= low && double (n.pitch()) <= high;
    });
}

NoteIds notesWithSamePitch (const Track& t, const NoteIds& seeds) { return samePitch (t, seeds, 0); }
NoteIds notesWithSamePitchClass (const Track& t, const NoteIds& seeds) { return samePitch (t, seeds, 12); }

NoteIds notesOfKind (const Track& t, NoteKind kind)
{
    return collect (t, [&] (const Note& n) { return n.kind == kind; });
}

NoteIds editedNotes (const Track& t)
{
    return collect (t, [&] (const Note& n) { return n.isEdited (t.offset); });
}

NoteIds invertSelection (const Track& t, const NoteIds& ids)
{
    const auto mask = detail::selectionMask (t, ids);
    NoteIds out;
    for (std::size_t i = 0; i < t.notes.size(); ++i)
        if (! mask[i]) out.push_back (t.notes[i].id);
    return out;
}

NoteIds notesBetween (const Track& t, NoteId a, NoteId b)
{
    int i = indexOf (t, a), j = indexOf (t, b);
    NoteIds out;
    if (i < 0 || j < 0) return out;
    if (i > j) std::swap (i, j);
    for (int k = i; k <= j; ++k) out.push_back (t.notes[(std::size_t) k].id);
    return out;
}

NoteIds sortedByTime (const Track& t, const NoteIds& ids)
{
    NoteIds out;
    for (auto i : detail::indicesOf (t, ids)) out.push_back (t.notes[i].id);
    return out;
}

NoteId nextNote (const Track& t, NoteId id)
{
    const int i = indexOf (t, id);
    return (i >= 0 && (std::size_t) i + 1 < t.notes.size()) ? t.notes[(std::size_t) i + 1].id : 0;
}

NoteId previousNote (const Track& t, NoteId id)
{
    const int i = indexOf (t, id);
    return i > 0 ? t.notes[(std::size_t) i - 1].id : 0;
}

NoteId noteAtTime (const Track& t, double time)
{
    for (const auto& n : t.notes)
        if (time >= n.start && time < n.end) return n.id;
    return 0;
}

NoteId firstNoteFrom (const Track& t, double time)
{
    for (const auto& n : t.notes)
        if (n.start >= time) return n.id;
    return 0;
}

bool selectionBounds (const Track& t, const NoteIds& ids, double& start, double& end)
{
    const auto idx = detail::indicesOf (t, ids);
    if (idx.empty()) return false;
    start = t.notes[idx.front()].start;
    end = t.notes[idx.front()].end;
    for (auto i : idx) end = std::max (end, t.notes[i].end);
    return true;
}
} // namespace vm::edit
