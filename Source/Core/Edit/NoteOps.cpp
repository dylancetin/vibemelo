#include "Core/Edit/NoteOps.h"
#include "Core/Edit/Detail.h"
#include <limits>

namespace vm::edit
{
using namespace detail;

namespace
{
    const double kInf = std::numeric_limits<double>::infinity();

    /** Runs fn (Note&) -> bool (changed?) on every selected note and collects the dirty range. */
    template <typename Fn>
    EditResult forSelected (Track& t, const NoteIds& ids, bool pitchedOnly, Fn&& fn)
    {
        EditResult r;
        const auto mask = selectionMask (t, ids);
        for (std::size_t i = 0; i < t.notes.size(); ++i)
        {
            auto& n = t.notes[i];
            if (! mask[i] || (pitchedOnly && n.kind != NoteKind::Pitched)) continue;
            if (fn (n)) markNote (r, t, n);
        }
        return r;
    }

    float clampFinite (float v, float lo, float hi, float fallback)
    {
        return std::isfinite (v) ? std::clamp (v, lo, hi) : fallback;
    }

    bool setPitchCentre (Note& n, double pitch)
    {
        const auto shift = float (std::clamp (pitch, double (kMinPitch), double (kMaxPitch)) - double (n.detectedPitch));
        if (shift == n.pitchShift) return false;
        n.pitchShift = shift;
        n.pitchEditedByHand = true;
        return true;
    }

    int indexOfNote (const Track& t, NoteId id)
    {
        for (std::size_t i = 0; i < t.notes.size(); ++i)
            if (t.notes[i].id == id) return int (i);
        return -1;
    }

    /** Removes the handle at srcTime if it lies on the straight line between its neighbours (it does nothing). */
    void removeCollinearHandle (Note& n, double srcTime)
    {
        for (std::size_t i = 0; i < n.timeHandles.size(); ++i)
        {
            if (n.timeHandles[i].srcTime != srcTime) continue;
            const TimeHandle prev = i > 0 ? n.timeHandles[i - 1] : TimeHandle { n.srcStart, n.start };
            const TimeHandle next = i + 1 < n.timeHandles.size() ? n.timeHandles[i + 1] : TimeHandle { n.srcEnd, n.end };
            const auto& h = n.timeHandles[i];
            const double cross = (h.dstTime - prev.dstTime) * (next.srcTime - prev.srcTime) - (h.srcTime - prev.srcTime) * (next.dstTime - prev.dstTime);
            if (std::abs (cross) < 1.0e-12) n.timeHandles.erase (n.timeHandles.begin() + long (i));
            return;
        }
    }
}

// ---- pitch ---------------------------------------------------------------------------------------

EditResult movePitch (const MusicContext& ctx, Track& t, const NoteIds& ids, double semitones, const PitchMove& o)
{
    if (! std::isfinite (semitones)) return {};
    double delta = semitones;
    const bool each = o.snap != PitchSnap::Off && o.snapEachNote;

    if (o.snap != PitchSnap::Off && ! each)
    {
        const auto mask = selectionMask (t, ids);
        const Note* anchor = nullptr;
        for (std::size_t i = 0; i < t.notes.size(); ++i)
        {
            const auto& n = t.notes[i];
            if (! mask[i] || n.kind != NoteKind::Pitched) continue;
            if (anchor == nullptr) anchor = &n;
            if (n.id == o.anchor) { anchor = &n; break; }
        }
        if (anchor == nullptr) return {};
        delta = snapPitch (ctx, double (anchor->pitch()) + semitones, o.snap, anchor->start) - double (anchor->pitch());
    }

    return forSelected (t, ids, true, [&] (Note& n) {
        return setPitchCentre (n, each ? snapPitch (ctx, double (n.pitch()) + semitones, o.snap, n.start) : double (n.pitch()) + delta);
    });
}

EditResult setPitch (Track& t, const NoteIds& ids, double midiPitch)
{
    if (! std::isfinite (midiPitch)) return {};
    return forSelected (t, ids, true, [&] (Note& n) { return setPitchCentre (n, midiPitch); });
}

EditResult nudgePitch (const MusicContext& ctx, Track& t, const NoteIds& ids, int steps, PitchSnap snap)
{
    if (steps == 0) return {};
    return forSelected (t, ids, true, [&] (Note& n) { return setPitchCentre (n, steppedPitch (ctx, double (n.pitch()), steps, snap, n.start)); });
}

EditResult setPitchModulation (Track& t, const NoteIds& ids, float amount)
{
    return forSelected (t, ids, true, [&] (Note& n) { return assign (n.pitchModulation, clampFinite (amount, kMinPitchScale, kMaxPitchScale, n.pitchModulation)); });
}
EditResult adjustPitchModulation (Track& t, const NoteIds& ids, float delta)
{
    return forSelected (t, ids, true, [&] (Note& n) { return assign (n.pitchModulation, clampFinite (n.pitchModulation + delta, kMinPitchScale, kMaxPitchScale, n.pitchModulation)); });
}
EditResult setPitchDrift (Track& t, const NoteIds& ids, float amount)
{
    return forSelected (t, ids, true, [&] (Note& n) { return assign (n.pitchDrift, clampFinite (amount, kMinPitchScale, kMaxPitchScale, n.pitchDrift)); });
}
EditResult adjustPitchDrift (Track& t, const NoteIds& ids, float delta)
{
    return forSelected (t, ids, true, [&] (Note& n) { return assign (n.pitchDrift, clampFinite (n.pitchDrift + delta, kMinPitchScale, kMaxPitchScale, n.pitchDrift)); });
}
EditResult setFormantShift (Track& t, const NoteIds& ids, float semitones)
{
    return forSelected (t, ids, true, [&] (Note& n) { return assign (n.formantShift, clampFinite (semitones, -kMaxFormantShift, kMaxFormantShift, n.formantShift)); });
}
EditResult adjustFormantShift (Track& t, const NoteIds& ids, float delta)
{
    return forSelected (t, ids, true, [&] (Note& n) { return assign (n.formantShift, clampFinite (n.formantShift + delta, -kMaxFormantShift, kMaxFormantShift, n.formantShift)); });
}

// ---- level ---------------------------------------------------------------------------------------

EditResult setGain (Track& t, const NoteIds& ids, float gainDb)
{
    return forSelected (t, ids, false, [&] (Note& n) { return assign (n.gainDb, clampFinite (gainDb, kMinGainDb, kMaxGainDb, n.gainDb)); });
}
EditResult adjustGain (Track& t, const NoteIds& ids, float deltaDb)
{
    return forSelected (t, ids, false, [&] (Note& n) { return assign (n.gainDb, clampFinite (n.gainDb + deltaDb, kMinGainDb, kMaxGainDb, n.gainDb)); });
}
EditResult setFadeIn (Track& t, const NoteIds& ids, float seconds)
{
    return forSelected (t, ids, false, [&] (Note& n) {
        const float room = std::max (0.0f, float (n.duration()) - n.fadeOut);
        return assign (n.fadeIn, clampFinite (seconds, 0.0f, room, n.fadeIn));
    });
}
EditResult setFadeOut (Track& t, const NoteIds& ids, float seconds)
{
    return forSelected (t, ids, false, [&] (Note& n) {
        const float room = std::max (0.0f, float (n.duration()) - n.fadeIn);
        return assign (n.fadeOut, clampFinite (seconds, 0.0f, room, n.fadeOut));
    });
}
EditResult setMuted (Track& t, const NoteIds& ids, bool muted)
{
    return forSelected (t, ids, false, [&] (Note& n) { return assign (n.muted, muted); });
}
EditResult toggleMuted (Track& t, const NoteIds& ids)
{
    bool anyAudible = false;
    for (auto i : indicesOf (t, ids)) anyAudible = anyAudible || ! t.notes[i].muted;
    return setMuted (t, ids, anyAudible);
}

EditResult setAttackSpeed (Track& t, const NoteIds& ids, float speed)
{
    return forSelected (t, ids, false, [&] (Note& n) { return assign (n.attackSpeed, clampFinite (speed, -1.0f, 1.0f, n.attackSpeed)); });
}
EditResult adjustAttackSpeed (Track& t, const NoteIds& ids, float delta)
{
    return forSelected (t, ids, false, [&] (Note& n) { return assign (n.attackSpeed, clampFinite (n.attackSpeed + delta, -1.0f, 1.0f, n.attackSpeed)); });
}

EditResult setNoteKind (Track& t, const NoteIds& ids, NoteKind kind)
{
    return forSelected (t, ids, false, [&] (Note& n) { return assign (n.kind, kind); });
}

// ---- time: move ----------------------------------------------------------------------------------

EditResult moveNotes (const TempoMap& tempo, Track& t, const NoteIds& ids, double delta, const TimeMove& o)
{
    if (! std::isfinite (delta)) return {};
    const auto mask = selectionMask (t, ids);
    const auto count = t.notes.size();
    int first = -1, anchor = -1;
    for (std::size_t i = 0; i < count; ++i)
        if (mask[i])
        {
            if (first < 0) first = int (i);
            if (t.notes[i].id == o.anchor) anchor = int (i);
        }
    if (first < 0) return {};
    if (anchor < 0) anchor = first;

    if (o.snap != TimeSnap::Off)
    {
        const double a = t.notes[(std::size_t) anchor].start;
        if (o.snap == TimeSnap::Absolute)
        {
            delta = snapTimeToGrid (tempo, a + delta, o.grid) - a;
        }
        else
        {
            const double b0 = tempo.beatAtSeconds (a), b1 = tempo.beatAtSeconds (a + delta);
            double len = o.grid.lengthInBeats();
            if (len <= 0.0) len = barLengthInBeats (signatureAtBar (tempo, barAtBeat (tempo, b0)));
            delta = tempo.secondsAtBeat (b0 + std::round ((b1 - b0) / len) * len) - a;
        }
    }

    EditResult r;
    if (o.stretchNeighbours)
    {
        // how far can the selection go before an unselected note is in the way or squeezed to its minimum?
        double roomRight = kInf, roomLeft = kInf;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (! mask[i]) continue;
            const auto& n = t.notes[i];
            if (i + 1 < count && ! mask[i + 1])
            {
                const auto& next = t.notes[i + 1];
                const bool passesOn = i + 2 < count && mask[i + 2] && joined (next, t.notes[i + 2]); // it just shifts along
                if (joined (n, next)) roomRight = std::min (roomRight, passesOn ? kInf : std::max (0.0, next.duration() - floorDuration (next)));
                else roomRight = std::min (roomRight, std::max (0.0, next.start - n.end));
            }
            if (i > 0 && ! mask[i - 1])
            {
                const auto& prev = t.notes[i - 1];
                const bool passesOn = i >= 2 && mask[i - 2] && joined (t.notes[i - 2], prev);
                if (joined (prev, n)) roomLeft = std::min (roomLeft, passesOn ? kInf : std::max (0.0, prev.duration() - floorDuration (prev)));
                else roomLeft = std::min (roomLeft, std::max (0.0, n.start - prev.end));
            }
        }
        delta = std::clamp (delta, -roomLeft, roomRight);
        if (delta == 0.0) return r;

        std::vector<double> starts (count), ends (count);
        for (std::size_t i = 0; i < count; ++i)
        {
            starts[i] = t.notes[i].start + (mask[i] ? delta : 0.0);
            ends[i] = t.notes[i].end + (mask[i] ? delta : 0.0);
        }
        for (std::size_t i = 0; i < count; ++i)
        {
            if (! mask[i]) continue;
            if (i + 1 < count && ! mask[i + 1] && joined (t.notes[i], t.notes[i + 1])) starts[i + 1] = ends[i];
            if (i > 0 && ! mask[i - 1] && joined (t.notes[i - 1], t.notes[i])) ends[i - 1] = starts[i];
        }
        for (std::size_t i = 0; i < count; ++i)
        {
            auto& n = t.notes[i];
            if (starts[i] == n.start && ends[i] == n.end) continue;
            markNote (r, t, n);
            setSpan (n, starts[i], ends[i]);
            markNote (r, t, n);
        }
        return r;
    }

    // free move: other notes are obstacles
    std::vector<const Note*> others;
    for (std::size_t i = 0; i < count; ++i)
        if (! mask[i]) others.push_back (&t.notes[i]);
    const auto blocked = [&] (double d) {
        for (std::size_t i = 0; i < count; ++i)
        {
            if (! mask[i]) continue;
            const double a = t.notes[i].start + d, b = t.notes[i].end + d;
            // first obstacle ending after a
            const auto it = std::partition_point (others.begin(), others.end(), [&] (const Note* u) { return u->end <= a + 1.0e-9; });
            if (it != others.end() && (*it)->start < b - 1.0e-9) return true;
        }
        return false;
    };
    if (blocked (delta))
    {
        double roomRight = kInf, roomLeft = kInf;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (! mask[i]) continue;
            if (i + 1 < count && ! mask[i + 1]) roomRight = std::min (roomRight, std::max (0.0, t.notes[i + 1].start - t.notes[i].end));
            if (i > 0 && ! mask[i - 1]) roomLeft = std::min (roomLeft, std::max (0.0, t.notes[i].start - t.notes[i - 1].end));
        }
        delta = std::clamp (delta, -roomLeft, roomRight);
    }
    if (delta == 0.0) return r;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (! mask[i]) continue;
        auto& n = t.notes[i];
        markNote (r, t, n);
        setSpan (n, n.start + delta, n.end + delta);
        markNote (r, t, n);
    }
    sortNotes (t);
    return r;
}

// ---- time: stretch -------------------------------------------------------------------------------

EditResult stretchNotes (Track& t, const NoteIds& ids, NoteEdge edge, double newTime, bool keepJoined)
{
    const auto idx = indicesOf (t, ids);
    if (idx.empty() || ! std::isfinite (newTime)) return {};
    const std::size_t i0 = idx.front(), i1 = idx.back();
    const double a = t.notes[i0].start, b = t.notes[i1].end, span = b - a;
    if (! (span > 0.0)) return {};

    double minFactor = 0.0;
    for (std::size_t i = i0; i <= i1; ++i)
        minFactor = std::max (minFactor, floorDuration (t.notes[i]) / t.notes[i].duration());

    EditResult r;
    Note* neighbour = nullptr;
    double target;
    if (edge == NoteEdge::End)
    {
        double hi = kInf;
        if (i1 + 1 < t.notes.size())
        {
            auto& next = t.notes[i1 + 1];
            if (keepJoined && joined (t.notes[i1], next)) { neighbour = &next; hi = next.end - floorDuration (next); }
            else hi = next.start;
        }
        target = std::clamp (newTime, a + span * minFactor, std::max (hi, b));
        if (target == b) return r;
    }
    else
    {
        double lo = -kInf;
        if (i0 > 0)
        {
            auto& prev = t.notes[i0 - 1];
            if (keepJoined && joined (prev, t.notes[i0])) { neighbour = &prev; lo = prev.start + floorDuration (prev); }
            else lo = prev.end;
        }
        target = std::clamp (newTime, std::min (lo, a), b - span * minFactor);
        if (target == a) return r;
    }

    const double factor = edge == NoteEdge::End ? (target - a) / span : (b - target) / span;
    const auto map = [&] (double x) { return edge == NoteEdge::End ? a + (x - a) * factor : b - (b - x) * factor; };
    for (std::size_t i = i0; i <= i1; ++i)
    {
        auto& n = t.notes[i];
        markNote (r, t, n);
        double s = map (n.start), e = map (n.end);
        if (i == i0 && edge == NoteEdge::Start) s = target;
        if (i == i0 && edge == NoteEdge::End) s = a;
        if (i == i1 && edge == NoteEdge::End) e = target;
        if (i == i1 && edge == NoteEdge::Start) e = b;
        if (i > i0) s = std::max (s, t.notes[i - 1].end); // rounding must not create an overlap
        setSpan (n, s, std::max (e, s + 1.0e-9));
        markNote (r, t, n);
    }
    if (neighbour != nullptr)
    {
        markNote (r, t, *neighbour);
        if (edge == NoteEdge::End) setSpan (*neighbour, target, neighbour->end);
        else setSpan (*neighbour, neighbour->start, target);
    }
    return r;
}

EditResult moveNoteEdge (Track& t, NoteId id, NoteEdge edge, double newTime, bool keepJoined)
{
    return stretchNotes (t, NoteIds { id }, edge, newTime, keepJoined);
}

// ---- time handles --------------------------------------------------------------------------------

EditResult addTimeHandle (Track& t, NoteId id, double time)
{
    auto* n = t.findNote (id);
    if (n == nullptr || ! std::isfinite (time)) return EditResult::failed ("no such note");
    if (time < n->start + kMinHandleGap || time > n->end - kMinHandleGap) return EditResult::failed ("too close to the note's end");
    const double src = noteSrcTimeAt (*n, time);
    const double srcGap = 1.0e-6;
    if (src < n->srcStart + srcGap || src > n->srcEnd - srcGap) return EditResult::failed ("too close to the note's end");

    std::size_t pos = 0;
    while (pos < n->timeHandles.size() && n->timeHandles[pos].dstTime < time) ++pos;
    if (pos > 0 && (time - n->timeHandles[pos - 1].dstTime < kMinHandleGap || src - n->timeHandles[pos - 1].srcTime < srcGap))
        return EditResult::failed ("too close to another time handle");
    if (pos < n->timeHandles.size() && (n->timeHandles[pos].dstTime - time < kMinHandleGap || n->timeHandles[pos].srcTime - src < srcGap))
        return EditResult::failed ("too close to another time handle");

    n->timeHandles.insert (n->timeHandles.begin() + long (pos), TimeHandle { src, time });
    EditResult r;
    r.changed = true;
    r.index = int (pos);
    return r;
}

EditResult moveTimeHandle (Track& t, NoteId id, int index, double newTime)
{
    auto* n = t.findNote (id);
    if (n == nullptr || index < 0 || index >= int (n->timeHandles.size()) || ! std::isfinite (newTime))
        return EditResult::failed ("no such time handle");
    const auto i = (std::size_t) index;
    const double lo = (i > 0 ? n->timeHandles[i - 1].dstTime : n->start) + kMinHandleGap;
    const double hi = (i + 1 < n->timeHandles.size() ? n->timeHandles[i + 1].dstTime : n->end) - kMinHandleGap;
    EditResult r;
    r.index = index;
    if (lo > hi) return r;
    const double target = std::clamp (newTime, lo, hi);
    if (target == n->timeHandles[i].dstTime) return r;
    n->timeHandles[i].dstTime = target;
    markNote (r, t, *n);
    return r;
}

EditResult removeTimeHandle (Track& t, NoteId id, int index)
{
    auto* n = t.findNote (id);
    if (n == nullptr || index < 0 || index >= int (n->timeHandles.size())) return EditResult::failed ("no such time handle");
    n->timeHandles.erase (n->timeHandles.begin() + index);
    EditResult r;
    markNote (r, t, *n);
    return r;
}

EditResult clearTimeHandles (Track& t, const NoteIds& ids)
{
    return forSelected (t, ids, false, [] (Note& n) {
        if (n.timeHandles.empty()) return false;
        n.timeHandles.clear();
        return true;
    });
}

int timeHandleAt (const Note& n, double time, double tolerance)
{
    int best = -1;
    double bestDist = tolerance;
    for (std::size_t i = 0; i < n.timeHandles.size(); ++i)
    {
        const double d = std::abs (n.timeHandles[i].dstTime - time);
        if (d <= bestDist)
        {
            bestDist = d;
            best = int (i);
        }
    }
    return best;
}

// ---- structure -----------------------------------------------------------------------------------

EditResult splitNote (Document& doc, TrackId trackId, NoteId id, double time)
{
    auto* t = doc.findTrack (trackId);
    if (t == nullptr) return EditResult::failed ("no such track");
    const int i = indexOfNote (*t, id);
    if (i < 0 || ! std::isfinite (time)) return EditResult::failed ("no such note");
    const Note original = t->notes[(std::size_t) i];
    if (time < original.start + kMinNoteDuration || time > original.end - kMinNoteDuration)
        return EditResult::failed ("too close to the note's end to split");
    const double src = noteSrcTimeAt (original, time);
    if (! (src > original.srcStart + 1.0e-6 && src < original.srcEnd - 1.0e-6)) return EditResult::failed ("too close to the note's end to split");

    Note left = original, right = original;
    trimEnd (left, time);
    left.fadeOut = 0.0f;
    std::erase_if (left.timeHandles, [&] (const TimeHandle& h) { return h.dstTime >= time; });
    sanitiseHandles (left);
    trimStart (right, time);
    right.fadeIn = 0.0f;
    right.id = doc.newId();
    clampFades (left);
    clampFades (right);
    remeasure (*t, left);
    remeasure (*t, right);

    EditResult r;
    r.created.push_back (right.id);
    r.markDirty (trackId, original.start, original.end);
    t->notes[(std::size_t) i] = std::move (left);
    t->notes.insert (t->notes.begin() + i + 1, std::move (right));
    return r;
}

namespace
{
    enum class MergeKind { No, Contiguous, AcrossGap };

    MergeKind mergeKind (const Note& a, const Note& b)
    {
        if (srcContiguous (a, b)) return MergeKind::Contiguous;
        if (b.srcStart > a.srcEnd && b.start - a.end > kJoinTolerance) return MergeKind::AcrossGap; // silence between, kept as is
        return MergeKind::No;
    }

    void mergeInto (Note& a, const Note& b, MergeKind kind)
    {
        const TimeHandle junction { a.srcEnd, a.end };
        a.timeHandles.push_back (junction);
        if (kind == MergeKind::AcrossGap) a.timeHandles.push_back ({ b.srcStart, b.start });
        a.timeHandles.insert (a.timeHandles.end(), b.timeHandles.begin(), b.timeHandles.end());
        a.srcEnd = b.srcEnd;
        a.end = b.end;
        a.fadeOut = b.fadeOut;
        a.pitchEditedByHand = a.pitchEditedByHand || b.pitchEditedByHand;
        sanitiseHandles (a);
        if (kind == MergeKind::Contiguous) removeCollinearHandle (a, junction.srcTime);
        clampFades (a);
    }
}

bool canMerge (const Track& t, NoteId left, NoteId right)
{
    const int i = indexOfNote (t, left);
    if (i < 0 || (std::size_t) i + 1 >= t.notes.size() || t.notes[(std::size_t) i + 1].id != right) return false;
    return mergeKind (t.notes[(std::size_t) i], t.notes[(std::size_t) i + 1]) != MergeKind::No;
}

EditResult mergeNotes (Track& t, const NoteIds& ids)
{
    EditResult r;
    auto mask = selectionMask (t, ids);
    for (std::size_t i = 0; i + 1 < t.notes.size();)
    {
        const auto kind = (mask[i] && mask[i + 1]) ? mergeKind (t.notes[i], t.notes[i + 1]) : MergeKind::No;
        if (kind == MergeKind::No)
        {
            ++i;
            continue;
        }
        r.markDirty (t.id, t.notes[i].start, t.notes[i + 1].end);
        r.removed.push_back (t.notes[i + 1].id);
        mergeInto (t.notes[i], t.notes[i + 1], kind);
        remeasure (t, t.notes[i]);
        t.notes.erase (t.notes.begin() + long (i) + 1);
        mask.erase (mask.begin() + long (i) + 1);
    }
    return r;
}

EditResult moveSeparation (Track& t, NoteId leftNote, double time)
{
    const int i = indexOfNote (t, leftNote);
    if (i < 0 || (std::size_t) i + 1 >= t.notes.size() || ! std::isfinite (time)) return EditResult::failed ("no note to the right");
    auto& a = t.notes[(std::size_t) i];
    auto& b = t.notes[(std::size_t) i + 1];
    if (! joined (a, b) || ! srcContiguous (a, b)) return EditResult::failed ("the notes are not joined");
    const double lo = a.start + kMinNoteDuration, hi = b.end - kMinNoteDuration;
    EditResult r;
    if (lo > hi) return r;
    const double target = std::clamp (time, lo, hi);
    if (std::abs (target - a.end) < 1.0e-12) return r;

    if (target < a.end)
    {
        const double src = noteSrcTimeAt (a, target);
        if (! (src > a.srcStart + 1.0e-6)) return r;
        const TimeHandle junction { a.srcEnd, a.end };
        std::vector<TimeHandle> handles;
        for (const auto& h : a.timeHandles)
            if (h.dstTime > target) handles.push_back (h);
        handles.push_back (junction);
        handles.insert (handles.end(), b.timeHandles.begin(), b.timeHandles.end());
        b.srcStart = src;
        b.start = target;
        b.timeHandles = std::move (handles);
        a.srcEnd = src;
        a.end = target;
        sanitiseHandles (a);
        sanitiseHandles (b);
        removeCollinearHandle (b, junction.srcTime);
    }
    else
    {
        const double src = noteSrcTimeAt (b, target);
        if (! (src < b.srcEnd - 1.0e-6)) return r;
        const TimeHandle junction { b.srcStart, b.start };
        a.timeHandles.push_back (junction);
        for (const auto& h : b.timeHandles)
            if (h.dstTime < target) a.timeHandles.push_back (h);
        std::erase_if (b.timeHandles, [&] (const TimeHandle& h) { return h.dstTime <= target; });
        a.srcEnd = src;
        a.end = target;
        b.srcStart = src;
        b.start = target;
        sanitiseHandles (a);
        sanitiseHandles (b);
        removeCollinearHandle (a, junction.srcTime);
    }
    clampFades (a);
    clampFades (b);
    remeasure (t, a);
    remeasure (t, b);
    r.markDirty (t.id, a.start, b.end);
    return r;
}

EditResult deleteNotes (Track& t, const NoteIds& ids)
{
    EditResult r;
    const auto mask = selectionMask (t, ids);
    std::vector<Note> kept;
    kept.reserve (t.notes.size());
    for (std::size_t i = 0; i < t.notes.size(); ++i)
    {
        if (mask[i])
        {
            markNote (r, t, t.notes[i]);
            r.removed.push_back (t.notes[i].id);
            t.addRemovedSource (t.notes[i].srcStart, t.notes[i].srcEnd);
        }
        else kept.push_back (std::move (t.notes[i]));
    }
    if (r.changed) t.notes = std::move (kept);
    return r;
}

EditResult clearRange (Document& doc, TrackId trackId, double t0, double t1)
{
    auto* t = doc.findTrack (trackId);
    if (t == nullptr) return EditResult::failed ("no such track");
    EditResult r;
    if (! std::isfinite (t0) || ! std::isfinite (t1) || ! (t1 > t0)) return r;

    std::vector<Note> out;
    out.reserve (t->notes.size() + 1);
    for (auto& n : t->notes)
    {
        if (n.end <= t0 + 1.0e-9 || n.start >= t1 - 1.0e-9)
        {
            out.push_back (std::move (n));
            continue;
        }
        markNote (r, *t, n);
        const bool keepLeft = t0 - n.start >= kMinNoteDuration, keepRight = n.end - t1 >= kMinNoteDuration;
        const Note original = n;
        bool idUsed = false;
        double cutStart = original.srcStart, cutEnd = original.srcEnd; // source audio that goes away
        if (keepLeft)
        {
            Note left = original;
            trimEnd (left, t0);
            std::erase_if (left.timeHandles, [&] (const TimeHandle& h) { return h.dstTime >= t0; });
            sanitiseHandles (left);
            left.fadeOut = 0.0f;
            if (left.srcEnd > left.srcStart)
            {
                remeasure (*t, left);
                cutStart = left.srcEnd;
                out.push_back (std::move (left));
                idUsed = true;
            }
        }
        if (keepRight)
        {
            Note right = original;
            trimStart (right, t1);
            right.fadeIn = 0.0f;
            if (right.srcEnd > right.srcStart)
            {
                if (idUsed)
                {
                    right.id = doc.newId();
                    r.created.push_back (right.id);
                }
                remeasure (*t, right);
                cutEnd = right.srcStart;
                out.push_back (std::move (right));
                idUsed = true;
            }
        }
        if (! idUsed) r.removed.push_back (original.id);
        t->addRemovedSource (cutStart, cutEnd);
    }
    if (r.changed) t->notes = std::move (out);
    return r;
}

// ---- reset ---------------------------------------------------------------------------------------

EditResult resetEdits (Track& t, const NoteIds& ids, unsigned what)
{
    EditResult r;
    const auto mask = selectionMask (t, ids);
    const auto count = t.notes.size();

    for (std::size_t i = 0; i < count; ++i)
    {
        if (! mask[i]) continue;
        auto& n = t.notes[i];
        bool c = false;
        if (what & Reset::PitchCenter)
        {
            c = assign (n.pitchShift, 0.0f) || c;
            n.pitchEditedByHand = false; // not audible: no dirty range for the flag alone
        }
        if (what & Reset::PitchModulation) c = assign (n.pitchModulation, 1.0f) || c;
        if (what & Reset::PitchDrift) c = assign (n.pitchDrift, 1.0f) || c;
        if (what & Reset::Formants) c = assign (n.formantShift, 0.0f) || c;
        if (what & Reset::Gain) c = assign (n.gainDb, 0.0f) || c;
        if (what & Reset::Fades) { c = assign (n.fadeIn, 0.0f) || c; c = assign (n.fadeOut, 0.0f) || c; }
        if (what & Reset::Mute) c = assign (n.muted, false) || c;
        if (what & Reset::AttackSpeed) c = assign (n.attackSpeed, 0.0f) || c;
        if ((what & Reset::TimeHandles) && ! n.timeHandles.empty()) { n.timeHandles.clear(); c = true; }
        if (c) markNote (r, t, n);
    }

    if (what & Reset::Timing)
    {
        struct Span { double start, end; std::size_t index; bool reset; };
        std::vector<Span> spans (count);
        bool any = false;
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& n = t.notes[i];
            const double s = n.srcStart + t.offset, e = n.srcEnd + t.offset;
            const bool wants = mask[i] && (std::abs (s - n.start) > 1.0e-12 || std::abs (e - n.end) > 1.0e-12);
            spans[i] = wants ? Span { s, e, i, true } : Span { n.start, n.end, i, false };
            any = any || wants;
        }
        // a note whose original place is taken keeps its current timing
        while (any)
        {
            auto sorted = spans;
            std::stable_sort (sorted.begin(), sorted.end(), [] (const Span& a, const Span& b) { return a.start < b.start; });
            bool conflict = false;
            for (std::size_t k = 1; k < sorted.size() && ! conflict; ++k)
            {
                if (sorted[k].start >= sorted[k - 1].end - 1.0e-9) continue;
                const auto& loser = sorted[k].reset ? sorted[k] : sorted[k - 1];
                if (! loser.reset) continue; // cannot happen: the current state has no overlaps
                const auto& n = t.notes[loser.index];
                spans[loser.index] = Span { n.start, n.end, loser.index, false };
                conflict = true;
            }
            if (! conflict) break;
        }
        bool moved = false;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (! spans[i].reset) continue;
            auto& n = t.notes[i];
            markNote (r, t, n);
            setSpan (n, spans[i].start, spans[i].end);
            markNote (r, t, n);
            moved = true;
        }
        if (moved) sortNotes (t);
    }
    return r;
}
} // namespace vm::edit
