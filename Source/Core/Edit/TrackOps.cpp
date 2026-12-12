#include "Core/Edit/TrackOps.h"
#include "Core/Edit/Detail.h"

namespace vm::edit
{
namespace
{
    EditResult changedIf (bool c)
    {
        EditResult r;
        r.changed = c;
        return r;
    }
    const char* kNoTrack = "no such track";
}

int trackIndex (const Document& doc, TrackId id)
{
    for (std::size_t i = 0; i < doc.tracks.size(); ++i)
        if (doc.tracks[i].id == id) return int (i);
    return -1;
}

TrackId addTrack (Document& doc, std::string name, int index)
{
    Track t;
    t.id = doc.newId();
    t.name = name.empty() ? "Track " + std::to_string (doc.tracks.size() + 1) : std::move (name);
    const auto id = t.id;
    if (index < 0 || index > int (doc.tracks.size())) index = int (doc.tracks.size());
    doc.tracks.insert (doc.tracks.begin() + index, std::move (t));
    return id;
}

EditResult removeTrack (Document& doc, TrackId id)
{
    const int i = trackIndex (doc, id);
    if (i < 0) return EditResult::failed (kNoTrack);
    EditResult r;
    const auto& t = doc.tracks[(std::size_t) i];
    r.changed = true;
    if (! t.notes.empty()) r.markDirty (id, t.notes.front().start, t.endTime());
    for (const auto& n : t.notes) r.removed.push_back (n.id);
    doc.tracks.erase (doc.tracks.begin() + i);
    return r;
}

EditResult moveTrack (Document& doc, TrackId id, int newIndex)
{
    const int i = trackIndex (doc, id);
    if (i < 0) return EditResult::failed (kNoTrack);
    newIndex = std::clamp (newIndex, 0, int (doc.tracks.size()) - 1);
    EditResult r;
    r.index = newIndex;
    if (newIndex == i) return r;
    Track t = std::move (doc.tracks[(std::size_t) i]);
    doc.tracks.erase (doc.tracks.begin() + i);
    doc.tracks.insert (doc.tracks.begin() + newIndex, std::move (t));
    r.changed = true;
    return r;
}

EditResult renameTrack (Document& doc, TrackId id, std::string name)
{
    auto* t = doc.findTrack (id);
    if (t == nullptr) return EditResult::failed (kNoTrack);
    if (t->name == name) return {};
    t->name = std::move (name);
    return changedIf (true);
}

EditResult setTrackColour (Document& doc, TrackId id, std::uint32_t argb)
{
    auto* t = doc.findTrack (id);
    return t == nullptr ? EditResult::failed (kNoTrack) : changedIf (detail::assign (t->colour, argb));
}

EditResult setTrackGain (Document& doc, TrackId id, float gainDb)
{
    auto* t = doc.findTrack (id);
    if (t == nullptr) return EditResult::failed (kNoTrack);
    if (! std::isfinite (gainDb)) return {};
    return changedIf (detail::assign (t->gainDb, std::clamp (gainDb, kMinTrackGainDb, kMaxTrackGainDb)));
}

EditResult setTrackPan (Document& doc, TrackId id, float pan)
{
    auto* t = doc.findTrack (id);
    if (t == nullptr) return EditResult::failed (kNoTrack);
    if (! std::isfinite (pan)) return {};
    return changedIf (detail::assign (t->pan, std::clamp (pan, -1.0f, 1.0f)));
}

EditResult setTrackMute (Document& doc, TrackId id, bool mute)
{
    auto* t = doc.findTrack (id);
    return t == nullptr ? EditResult::failed (kNoTrack) : changedIf (detail::assign (t->mute, mute));
}

EditResult setTrackSolo (Document& doc, TrackId id, bool solo, bool exclusive)
{
    auto* t = doc.findTrack (id);
    if (t == nullptr) return EditResult::failed (kNoTrack);
    bool c = detail::assign (t->solo, solo);
    if (exclusive)
        for (auto& other : doc.tracks)
            if (other.id != id) c = detail::assign (other.solo, false) || c;
    return changedIf (c);
}

EditResult setTrackShownAsReference (Document& doc, TrackId id, bool shown)
{
    auto* t = doc.findTrack (id);
    return t == nullptr ? EditResult::failed (kNoTrack) : changedIf (detail::assign (t->showAsReference, shown));
}

bool isTrackAudible (const Document& doc, TrackId id)
{
    const auto* t = doc.findTrack (id);
    if (t == nullptr || t->mute) return false;
    bool anySolo = false;
    for (const auto& other : doc.tracks) anySolo = anySolo || other.solo;
    return ! anySolo || t->solo;
}

EditResult setTrackOffset (Document& doc, TrackId id, double offset)
{
    auto* t = doc.findTrack (id);
    if (t == nullptr) return EditResult::failed (kNoTrack);
    if (! std::isfinite (offset) || offset == t->offset) return {};
    const double delta = offset - t->offset;
    EditResult r;
    r.changed = true;
    for (auto& n : t->notes)
    {
        detail::markNote (r, *t, n);
        detail::setSpan (n, n.start + delta, n.end + delta);
        detail::markNote (r, *t, n);
    }
    t->offset = offset;
    return r;
}
} // namespace vm::edit
