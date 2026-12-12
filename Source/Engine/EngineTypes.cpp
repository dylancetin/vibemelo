#include "EngineTypes.h"
#include <juce_events/juce_events.h>
#include <algorithm>
#include <unordered_map>

namespace vm
{
std::vector<TimeRange> ProjectState::materialOnTimeline (const Track& t) const
{
    std::vector<TimeRange> out;
    if (t.audio == nullptr) return out;
    const auto it = extras.find (t.id);
    if (it == extras.end() || it->second.material.empty())
        out.push_back ({ t.offset, t.offset + t.audio->duration() });
    else
        for (const auto& m : it->second.material)
            out.push_back ({ t.offset + m.start, t.offset + m.end });
    return out;
}

bool anyTrackSoloed (const Document& doc)
{
    return std::any_of (doc.tracks.begin(), doc.tracks.end(), [] (const Track& t) { return t.solo; });
}

StereoGain trackMixGain (const Track& t, bool anySolo)
{
    if (t.mute || (anySolo && ! t.solo)) return { 0.0f, 0.0f };
    const auto g = float (dbToGain (double (t.gainDb)));
    const float pan = std::clamp (t.pan, -1.0f, 1.0f);
    return { g * std::min (1.0f, 1.0f - pan), g * std::min (1.0f, 1.0f + pan) };
}

bool notesEqual (const Note& a, const Note& b)
{
    if (! (a.id == b.id && a.kind == b.kind && a.srcStart == b.srcStart && a.srcEnd == b.srcEnd
           && a.detectedPitch == b.detectedPitch && a.detectedRms == b.detectedRms && a.detectedPeak == b.detectedPeak
           && a.start == b.start && a.end == b.end && a.pitchShift == b.pitchShift
           && a.pitchModulation == b.pitchModulation && a.pitchDrift == b.pitchDrift
           && a.formantShift == b.formantShift && a.gainDb == b.gainDb && a.fadeIn == b.fadeIn
           && a.fadeOut == b.fadeOut && a.attackSpeed == b.attackSpeed && a.muted == b.muted && a.pitchEditedByHand == b.pitchEditedByHand
           && a.timeHandles.size() == b.timeHandles.size()))
        return false;
    for (std::size_t i = 0; i < a.timeHandles.size(); ++i)
        if (a.timeHandles[i].srcTime != b.timeHandles[i].srcTime || a.timeHandles[i].dstTime != b.timeHandles[i].dstTime)
            return false;
    return true;
}

bool notesEqual (const std::vector<Note>& a, const std::vector<Note>& b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (! notesEqual (a[i], b[i])) return false;
    return true;
}

RenderRanges diffForRender (const Document& before, const Document& after)
{
    // A changed note can influence its neighbours (transitions, crossfades), so widen what is re-rendered.
    constexpr double pad = 0.1;
    RenderRanges out;
    for (const auto& t : after.tracks)
    {
        const Track* old = before.findTrack (t.id);
        if (old == nullptr || old->audio != t.audio || old->pitch != t.pitch || old->offset != t.offset)
        {
            out.addTrack (t.id);
            continue;
        }
        auto addNote = [&] (const Note& n, double offset)
        {
            out.add (t.id, n.start - pad, n.end + pad);
            // the place where the note's source audio plays when no note claims it
            if (n.srcStart + offset != n.start || n.srcEnd + offset != n.end)
                out.add (t.id, n.srcStart + offset - pad, n.srcEnd + offset + pad);
        };
        // deleted audio falls silent at its original place (and comes back on undo)
        const auto removedEqual = [] (const std::vector<SourceRange>& a, const std::vector<SourceRange>& b)
        {
            return a.size() == b.size()
                && std::equal (a.begin(), a.end(), b.begin(), [] (const SourceRange& x, const SourceRange& y) { return x.start == y.start && x.end == y.end; });
        };
        if (! removedEqual (old->removedSource, t.removedSource))
            for (const auto* list : { &old->removedSource, &t.removedSource })
                for (const auto& x : *list) out.add (t.id, x.start + t.offset - pad, x.end + t.offset + pad);
        if (notesEqual (old->notes, t.notes)) continue;
        std::unordered_map<NoteId, const Note*> oldById;
        oldById.reserve (old->notes.size());
        for (const auto& n : old->notes) oldById[n.id] = &n;
        for (const auto& n : t.notes)
        {
            const auto it = oldById.find (n.id);
            if (it == oldById.end()) { addNote (n, t.offset); continue; }
            if (! notesEqual (*it->second, n)) { addNote (*it->second, old->offset); addNote (n, t.offset); }
            oldById.erase (it);
        }
        for (const auto& [id, n] : oldById) addNote (*n, old->offset); // removed notes
    }
    return out;
}

bool isMessageThreadOrNone()
{
    auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    return mm == nullptr || mm->isThisTheMessageThread();
}
} // namespace vm
