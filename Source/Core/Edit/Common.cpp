#include "Core/Analysis/Analysis.h"
#include "Core/Edit/Detail.h"
#include "Core/Edit/Drag.h"
#include "Core/Edit/Validate.h"
#include <unordered_map>
#include <unordered_set>

namespace vm::edit
{
// ---- EditResult ----------------------------------------------------------------------------------

void EditResult::markDirty (TrackId track, double start, double end)
{
    changed = true;
    if (end < start) std::swap (start, end);
    for (auto& d : dirty)
        if (d.track == track)
        {
            d.start = std::min (d.start, start);
            d.end = std::max (d.end, end);
            return;
        }
    dirty.push_back ({ track, start, end });
}

void EditResult::merge (const EditResult& other)
{
    changed = changed || other.changed;
    for (const auto& d : other.dirty) markDirty (d.track, d.start, d.end);
    created.insert (created.end(), other.created.begin(), other.created.end());
    removed.insert (removed.end(), other.removed.begin(), other.removed.end());
    if (other.index >= 0) index = other.index;
    if (failure == nullptr) failure = other.failure;
    if (changed) failure = nullptr;
}

const DirtyRange* EditResult::dirtyFor (TrackId track) const
{
    for (const auto& d : dirty)
        if (d.track == track) return &d;
    return nullptr;
}

// ---- detail --------------------------------------------------------------------------------------

namespace detail
{
    std::vector<char> selectionMask (const Track& t, const NoteIds& ids)
    {
        std::vector<char> mask (t.notes.size(), 0);
        if (ids.empty()) return mask;
        if (ids.size() == 1)
        {
            for (std::size_t i = 0; i < t.notes.size(); ++i) mask[i] = t.notes[i].id == ids.front();
            return mask;
        }
        const std::unordered_set<NoteId> set (ids.begin(), ids.end());
        for (std::size_t i = 0; i < t.notes.size(); ++i) mask[i] = set.count (t.notes[i].id) != 0;
        return mask;
    }

    std::vector<std::size_t> indicesOf (const Track& t, const NoteIds& ids)
    {
        const auto mask = selectionMask (t, ids);
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < mask.size(); ++i)
            if (mask[i]) out.push_back (i);
        return out;
    }

    double floorDuration (const Note& n)
    {
        return std::min (n.duration(), std::max (kMinNoteDuration, n.srcDuration() / kMaxCompression));
    }

    void sanitiseHandles (Note& n)
    {
        const double eps = 1.0e-9;
        std::vector<TimeHandle> kept;
        double lastSrc = n.srcStart, lastDst = n.start;
        for (const auto& h : n.timeHandles)
        {
            if (! (h.srcTime > lastSrc + eps && h.dstTime > lastDst + eps)) continue;
            if (! (h.srcTime < n.srcEnd - eps && h.dstTime < n.end - eps)) continue;
            kept.push_back (h);
            lastSrc = h.srcTime;
            lastDst = h.dstTime;
        }
        if (kept.size() != n.timeHandles.size()) n.timeHandles = std::move (kept);
    }

    void clampFades (Note& n)
    {
        const auto dur = float (std::max (0.0, n.duration()));
        n.fadeIn = std::clamp (n.fadeIn, 0.0f, dur);
        n.fadeOut = std::clamp (n.fadeOut, 0.0f, std::max (0.0f, dur - n.fadeIn));
    }

    void setSpan (Note& n, double newStart, double newEnd)
    {
        const double oldStart = n.start, oldDur = n.duration(), newDur = newEnd - newStart;
        for (auto& h : n.timeHandles)
            h.dstTime = oldDur > 0.0 ? newStart + (h.dstTime - oldStart) * newDur / oldDur : newStart;
        n.start = newStart;
        n.end = newEnd;
        sanitiseHandles (n);
        clampFades (n);
    }

    void sortNotes (Track& t)
    {
        std::stable_sort (t.notes.begin(), t.notes.end(), [] (const Note& a, const Note& b) { return a.start < b.start; });
    }

    void remeasure (const Track& t, Note& n)
    {
        if (t.audio != nullptr && t.pitch != nullptr) measureNote (*t.audio, *t.pitch, n);
    }

    void trimEnd (Note& n, double t)
    {
        n.srcEnd = noteSrcTimeAt (n, t);
        n.end = t;
        sanitiseHandles (n);
        clampFades (n);
    }

    void trimStart (Note& n, double t)
    {
        n.srcStart = noteSrcTimeAt (n, t);
        n.start = t;
        // handles before the new start are no longer inside; sanitise drops them
        std::erase_if (n.timeHandles, [&] (const TimeHandle& h) { return h.dstTime <= t || h.srcTime <= n.srcStart; });
        sanitiseHandles (n);
        clampFades (n);
    }
}

// ---- snapshots and drags -------------------------------------------------------------------------

bool notesEqual (const Note& a, const Note& b)
{
    if (a.timeHandles.size() != b.timeHandles.size()) return false;
    for (std::size_t i = 0; i < a.timeHandles.size(); ++i)
        if (a.timeHandles[i].srcTime != b.timeHandles[i].srcTime || a.timeHandles[i].dstTime != b.timeHandles[i].dstTime)
            return false;
    return a.id == b.id && a.kind == b.kind && a.srcStart == b.srcStart && a.srcEnd == b.srcEnd
        && a.detectedPitch == b.detectedPitch && a.detectedRms == b.detectedRms && a.detectedPeak == b.detectedPeak
        && a.start == b.start && a.end == b.end && a.pitchShift == b.pitchShift && a.pitchModulation == b.pitchModulation
        && a.pitchDrift == b.pitchDrift && a.formantShift == b.formantShift && a.gainDb == b.gainDb
        && a.fadeIn == b.fadeIn && a.fadeOut == b.fadeOut && a.attackSpeed == b.attackSpeed && a.muted == b.muted
        && a.pitchEditedByHand == b.pitchEditedByHand;
}

bool diffRange (const std::vector<Note>& before, const std::vector<Note>& after, double& start, double& end)
{
    bool any = false;
    const auto add = [&] (const Note& n)
    {
        start = any ? std::min (start, n.start) : n.start;
        end = any ? std::max (end, n.end) : n.end;
        any = true;
    };

    if (before.size() == after.size())
    {
        // fast path: same ids at the same positions
        bool sameOrder = true;
        for (std::size_t i = 0; i < before.size() && sameOrder; ++i) sameOrder = before[i].id == after[i].id;
        if (sameOrder)
        {
            for (std::size_t i = 0; i < before.size(); ++i)
                if (! notesEqual (before[i], after[i]))
                {
                    add (before[i]);
                    add (after[i]);
                }
            return any;
        }
    }

    std::unordered_map<NoteId, const Note*> old;
    for (const auto& n : before) old[n.id] = &n;
    for (const auto& n : after)
    {
        const auto it = old.find (n.id);
        if (it == old.end())
        {
            add (n);
            continue;
        }
        if (! notesEqual (*it->second, n))
        {
            add (*it->second);
            add (n);
        }
        old.erase (it);
    }
    for (const auto& [id, n] : old) add (*n);
    return any;
}

TrackSnapshot takeSnapshot (const Track& t) { return { t.id, t.notes }; }

EditResult restoreSnapshot (Track& t, const TrackSnapshot& s)
{
    EditResult r;
    double a = 0.0, b = 0.0;
    if (diffRange (t.notes, s.notes, a, b))
    {
        t.notes = s.notes;
        r.markDirty (t.id, a, b);
    }
    return r;
}

bool TrackDrag::modified (const Track& track) const
{
    double a = 0.0, b = 0.0;
    return diffRange (snapshot.notes, track.notes, a, b);
}

EditResult TrackDrag::finish (Track& track, EditResult r)
{
    double a = 0.0, b = 0.0;
    const bool differs = diffRange (snapshot.notes, track.notes, a, b);
    std::erase_if (r.dirty, [&] (const DirtyRange& d) { return d.track == track.id; });
    r.changed = ! r.dirty.empty();
    if (differs) r.markDirty (track.id, a, b);
    if (hasPrevious) r.markDirty (track.id, previousStart, previousEnd);
    hasPrevious = differs;
    previousStart = a;
    previousEnd = b;
    if (r.changed) r.failure = nullptr;
    return r;
}

namespace
{
    bool sameTempo (const TempoMap& a, const TempoMap& b)
    {
        if (a.tempos.size() != b.tempos.size() || a.signatures.size() != b.signatures.size()) return false;
        for (std::size_t i = 0; i < a.tempos.size(); ++i)
            if (a.tempos[i].beat != b.tempos[i].beat || a.tempos[i].bpm != b.tempos[i].bpm) return false;
        for (std::size_t i = 0; i < a.signatures.size(); ++i)
            if (a.signatures[i].bar != b.signatures[i].bar || a.signatures[i].numerator != b.signatures[i].numerator
                || a.signatures[i].denominator != b.signatures[i].denominator)
                return false;
        return true;
    }

    bool sameChords (const std::vector<ChordEvent>& a, const std::vector<ChordEvent>& b)
    {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (a[i].startBeat != b[i].startBeat || a[i].endBeat != b[i].endBeat || a[i].root != b[i].root
                || a[i].quality != b[i].quality || a[i].bass != b[i].bass)
                return false;
        return true;
    }
}

DocumentDrag::DocumentDrag (const Document& doc)
    : tempo (doc.tempo), scale (doc.scale), tuning (doc.tuning), chords (doc.chords)
{
    for (const auto& t : doc.tracks) tracks.push_back (takeSnapshot (t));
}

void DocumentDrag::restore (Document& doc) const
{
    for (const auto& s : tracks)
        if (auto* t = doc.findTrack (s.track)) t->notes = s.notes;
    doc.tempo = tempo;
    doc.scale = scale;
    doc.tuning = tuning;
    doc.chords = chords;
}

bool DocumentDrag::contextDiffers (const Document& doc) const
{
    return ! sameTempo (doc.tempo, tempo) || ! sameChords (doc.chords, chords) || doc.scale.tonic != scale.tonic
        || doc.scale.name != scale.name || doc.scale.degreeCents != scale.degreeCents
        || doc.tuning.referenceHz != tuning.referenceHz || doc.tuning.name != tuning.name
        || doc.tuning.centsOffset != tuning.centsOffset;
}

bool DocumentDrag::modified (const Document& doc) const
{
    if (contextDiffers (doc)) return true;
    for (const auto& s : tracks)
        if (const auto* t = doc.findTrack (s.track))
        {
            double a = 0.0, b = 0.0;
            if (diffRange (s.notes, t->notes, a, b)) return true;
        }
    return false;
}

EditResult DocumentDrag::finish (Document& doc, EditResult r)
{
    std::vector<Previous> current;
    const bool context = contextDiffers (doc);
    EditResult out;
    out.created = std::move (r.created);
    out.removed = std::move (r.removed);
    out.index = r.index;
    out.changed = context || previousContext;
    for (const auto& s : tracks)
        if (const auto* t = doc.findTrack (s.track))
        {
            double a = 0.0, b = 0.0;
            if (diffRange (s.notes, t->notes, a, b))
            {
                out.markDirty (s.track, a, b);
                current.push_back ({ s.track, a, b });
            }
        }
    for (const auto& p : previous) out.markDirty (p.track, p.start, p.end);
    previous = std::move (current);
    previousContext = context;
    if (! out.changed) out.failure = r.failure;
    return out;
}

// ---- validation ----------------------------------------------------------------------------------

std::string validateNote (const Note& n)
{
    const auto id = "note " + std::to_string (n.id) + ": ";
    for (double v : { n.srcStart, n.srcEnd, n.start, n.end })
        if (! std::isfinite (v)) return id + "non-finite time";
    for (float v : { n.detectedPitch, n.detectedRms, n.detectedPeak, n.pitchShift, n.pitchModulation, n.pitchDrift,
                     n.formantShift, n.gainDb, n.fadeIn, n.fadeOut, n.attackSpeed })
        if (! std::isfinite (v)) return id + "non-finite parameter";
    if (! (n.end > n.start)) return id + "empty or negative timeline span";
    if (! (n.srcEnd > n.srcStart)) return id + "empty or negative source slice";
    if (n.fadeIn < 0.0f || n.fadeOut < 0.0f) return id + "negative fade";
    if (double (n.fadeIn) + double (n.fadeOut) > n.duration() + 1.0e-4) return id + "fades longer than the note";
    if (n.attackSpeed < -1.0f || n.attackSpeed > 1.0f) return id + "attack speed out of range";
    double lastSrc = n.srcStart, lastDst = n.start;
    for (const auto& h : n.timeHandles)
    {
        if (! std::isfinite (h.srcTime) || ! std::isfinite (h.dstTime)) return id + "non-finite time handle";
        if (! (h.srcTime > lastSrc && h.dstTime > lastDst)) return id + "time handles not strictly increasing";
        if (! (h.srcTime < n.srcEnd && h.dstTime < n.end)) return id + "time handle outside the note";
        lastSrc = h.srcTime;
        lastDst = h.dstTime;
    }
    return {};
}

std::string validateTrack (const Track& t)
{
    for (std::size_t i = 0; i < t.notes.size(); ++i)
    {
        if (auto e = validateNote (t.notes[i]); ! e.empty()) return e;
        if (i > 0)
        {
            const auto& a = t.notes[i - 1];
            const auto& b = t.notes[i];
            const auto pair = "notes " + std::to_string (a.id) + " and " + std::to_string (b.id);
            if (b.start < a.start) return pair + " not sorted by start";
            if (b.start < a.end - 1.0e-9) return pair + " overlap";
        }
    }
    if (! std::isfinite (t.gainDb) || ! std::isfinite (t.pan) || ! std::isfinite (t.offset)) return "track with non-finite parameter";
    return {};
}

std::string validateDocument (const Document& doc)
{
    std::unordered_set<std::uint64_t> ids;
    for (const auto& t : doc.tracks)
    {
        if (auto e = validateTrack (t); ! e.empty()) return "track " + std::to_string (t.id) + ": " + e;
        if (t.id == 0 || t.id >= doc.nextId || ! ids.insert (t.id).second) return "bad or duplicate track id " + std::to_string (t.id);
        for (const auto& n : t.notes)
            if (n.id == 0 || n.id >= doc.nextId || ! ids.insert (n.id).second) return "bad or duplicate note id " + std::to_string (n.id);
    }

    const auto& tm = doc.tempo;
    if (tm.tempos.empty() || tm.tempos.front().beat != 0.0) return "tempo map must start at beat 0";
    for (std::size_t i = 0; i < tm.tempos.size(); ++i)
    {
        if (! (tm.tempos[i].bpm > 0.0) || ! std::isfinite (tm.tempos[i].bpm) || ! std::isfinite (tm.tempos[i].beat)) return "bad tempo event";
        if (i > 0 && ! (tm.tempos[i].beat > tm.tempos[i - 1].beat)) return "tempo events not sorted";
    }
    if (tm.signatures.empty() || tm.signatures.front().bar != 0) return "signatures must start at bar 0";
    for (std::size_t i = 0; i < tm.signatures.size(); ++i)
    {
        const auto& s = tm.signatures[i];
        if (s.numerator < 1 || s.denominator < 1 || (s.denominator & (s.denominator - 1)) != 0) return "bad time signature";
        if (i > 0 && s.bar <= tm.signatures[i - 1].bar) return "signatures not sorted";
    }

    for (std::size_t i = 0; i < doc.chords.size(); ++i)
    {
        const auto& c = doc.chords[i];
        if (! std::isfinite (c.startBeat) || ! std::isfinite (c.endBeat) || ! (c.endBeat > c.startBeat)) return "bad chord span";
        if (c.root < 0 || c.root > 11 || c.bass < -1 || c.bass > 11) return "bad chord root or bass";
        if (i > 0 && c.startBeat < doc.chords[i - 1].endBeat - 1.0e-9) return "chords overlap or are not sorted";
    }

    if (doc.scale.tonic < 0 || doc.scale.tonic > 11) return "bad scale tonic";
    if (doc.scale.degreeCents.empty() || doc.scale.degreeCents.front() != 0.0f) return "scale must start with degree 0";
    for (std::size_t i = 1; i < doc.scale.degreeCents.size(); ++i)
        if (! (doc.scale.degreeCents[i] > doc.scale.degreeCents[i - 1]) || ! (doc.scale.degreeCents[i] < 1200.0f)) return "scale degrees not ascending below 1200";
    if (! (doc.tuning.referenceHz > 0.0) || ! std::isfinite (doc.tuning.referenceHz)) return "bad reference pitch";
    for (float c : doc.tuning.centsOffset)
        if (! std::isfinite (c)) return "bad tuning offset";
    return {};
}
} // namespace vm::edit
