#include "Session.h"
#include <algorithm>

namespace vm
{
namespace
{
constexpr std::size_t maxUndoSteps = 200;

bool contextEqual (const Document& a, const Document& b)
{
    if (a.tempo.tempos.size() != b.tempo.tempos.size() || a.tempo.signatures.size() != b.tempo.signatures.size()
        || a.chords.size() != b.chords.size())
        return false;
    for (std::size_t i = 0; i < a.tempo.tempos.size(); ++i)
        if (a.tempo.tempos[i].beat != b.tempo.tempos[i].beat || a.tempo.tempos[i].bpm != b.tempo.tempos[i].bpm) return false;
    for (std::size_t i = 0; i < a.tempo.signatures.size(); ++i)
    {
        const auto& x = a.tempo.signatures[i];
        const auto& y = b.tempo.signatures[i];
        if (x.bar != y.bar || x.numerator != y.numerator || x.denominator != y.denominator) return false;
    }
    if (a.scale.tonic != b.scale.tonic || a.scale.name != b.scale.name || a.scale.degreeCents != b.scale.degreeCents) return false;
    if (a.tuning.referenceHz != b.tuning.referenceHz || a.tuning.name != b.tuning.name || a.tuning.centsOffset != b.tuning.centsOffset)
        return false;
    for (std::size_t i = 0; i < a.chords.size(); ++i)
    {
        const auto& x = a.chords[i];
        const auto& y = b.chords[i];
        if (x.startBeat != y.startBeat || x.endBeat != y.endBeat || x.root != y.root || x.quality != y.quality || x.bass != y.bass)
            return false;
    }
    return true;
}
} // namespace

Session::Session() = default;
Session::~Session() = default;

const TrackExtra* Session::trackExtra (TrackId id) const
{
    const auto it = current.state.extras.find (id);
    return it != current.state.extras.end() ? &it->second : nullptr;
}

DocumentChange Session::describe (const ProjectState& before, const ProjectState& after, const RenderRanges& reported, DocumentChange::Kind kind)
{
    DocumentChange c;
    c.kind = kind;
    const auto& a = before.doc;
    const auto& b = after.doc;
    if (kind == DocumentChange::Kind::Reset)
    {
        for (const auto& t : b.tracks) c.ranges.push_back ({ t.id, 0.0, std::numeric_limits<double>::max() });
        c.trackListChanged = c.trackPropertiesChanged = c.contextChanged = c.masterLevelChanged = true;
        return c;
    }
    c.ranges = diffForRender (a, b).ranges;
    c.ranges.insert (c.ranges.end(), reported.ranges.begin(), reported.ranges.end());

    c.trackListChanged = a.tracks.size() != b.tracks.size();
    for (std::size_t i = 0; i < b.tracks.size() && ! c.trackListChanged; ++i)
    {
        const auto& x = a.tracks[i];
        const auto& y = b.tracks[i];
        if (x.id != y.id || x.audio != y.audio || x.pitch != y.pitch) c.trackListChanged = true;
        else if (x.name != y.name || x.colour != y.colour || x.algorithm != y.algorithm || x.offset != y.offset
                 || x.gainDb != y.gainDb || x.pan != y.pan || x.mute != y.mute || x.solo != y.solo
                 || x.showAsReference != y.showAsReference)
            c.trackPropertiesChanged = true;
    }
    if (before.extras != after.extras) c.trackPropertiesChanged = true;
    c.contextChanged = ! contextEqual (a, b);
    c.masterLevelChanged = before.masterGainDb != after.masterGainDb;
    return c;
}

bool Session::statesEqual (const ProjectState& a, const ProjectState& b)
{
    return describe (a, b, {}, DocumentChange::Kind::Edit).isEmpty();
}

void Session::normalise (bool& selectionChangedFlag, bool& activeChangedFlag)
{
    auto& doc = current.state.doc;
    if (! current.selection.empty())
    {
        std::set<NoteId> alive;
        for (const auto& t : doc.tracks)
            for (const auto& n : t.notes)
                if (current.selection.count (n.id) != 0) alive.insert (n.id);
        if (alive.size() != current.selection.size())
        {
            current.selection = std::move (alive);
            selectionChangedFlag = true;
        }
    }
    if (doc.findTrack (current.activeTrack) == nullptr)
    {
        const TrackId replacement = doc.tracks.empty() ? 0 : doc.tracks.front().id;
        if (replacement != current.activeTrack)
        {
            current.activeTrack = replacement;
            activeChangedFlag = true;
        }
    }
    for (auto it = current.state.extras.begin(); it != current.state.extras.end();)
        it = doc.findTrack (it->first) == nullptr ? current.state.extras.erase (it) : std::next (it);
}

void Session::publish (const ProjectState& before, const RenderRanges& reported, DocumentChange::Kind kind, bool undoChanged,
                       const std::set<NoteId>& oldSelection, TrackId oldActive)
{
    bool selChanged = false, activeChanged = false;
    normalise (selChanged, activeChanged);
    selChanged = selChanged || oldSelection != current.selection;
    activeChanged = activeChanged || oldActive != current.activeTrack;

    const auto change = describe (before, current.state, reported, kind);
    if (engineHook) engineHook (change);
    listeners.call ([&] (SessionListener& l) { l.documentChanged (change); });
    if (selChanged) listeners.call ([] (SessionListener& l) { l.selectionChanged(); });
    if (activeChanged) listeners.call ([] (SessionListener& l) { l.activeTrackChanged(); });
    if (undoChanged) listeners.call ([] (SessionListener& l) { l.undoStateChanged(); });
}

void Session::pushUndo (Step step)
{
    undoStack.push_back (std::move (step));
    if (undoStack.size() > maxUndoSteps) undoStack.erase (undoStack.begin());
    redoStack.clear();
}

bool Session::perform (const juce::String& name, const EditFn& fn)
{
    return performOnState (name, [&fn] (ProjectState& s) { return fn (s.doc); });
}

bool Session::performOnState (const juce::String& name, const StateEditFn& fn)
{
    if (gestureActive) endGesture();
    Snapshot before = current;
    const auto reported = fn (current.state);
    if (reported.ranges.empty() && statesEqual (before.state, current.state))
    {
        current = std::move (before);
        return false;
    }
    current.serial = ++serialCounter;
    const auto oldSelection = before.selection;
    const auto oldActive = before.activeTrack;
    const auto beforeState = before.state;
    pushUndo ({ name, std::move (before) });
    publish (beforeState, reported, DocumentChange::Kind::Edit, true, oldSelection, oldActive);
    return true;
}

void Session::beginGesture (const juce::String& name)
{
    if (gestureActive) endGesture();
    gestureActive = true;
    gestureName = name;
    gestureBase = current;
}

void Session::updateGesture (const EditFn& fn)
{
    if (! gestureActive) return;
    const ProjectState previous = std::move (current.state);
    current.state = gestureBase.state;
    const auto reported = fn (current.state.doc);
    current.serial = ++serialCounter;
    const auto selection = current.selection;
    publish (previous, reported, DocumentChange::Kind::Gesture, false, selection, current.activeTrack);
}

void Session::endGesture()
{
    if (! gestureActive) return;
    gestureActive = false;
    if (statesEqual (gestureBase.state, current.state))
        current.serial = gestureBase.serial;
    else
    {
        current.serial = ++serialCounter;
        pushUndo ({ gestureName, std::move (gestureBase) });
    }
    gestureBase = {};
    listeners.call ([] (SessionListener& l) { l.undoStateChanged(); });
}

void Session::cancelGesture()
{
    if (! gestureActive) return;
    gestureActive = false;
    const Snapshot old = std::move (current);
    current = std::move (gestureBase);
    gestureBase = {};
    publish (old.state, {}, DocumentChange::Kind::Gesture, true, old.selection, old.activeTrack);
}

void Session::amend (const StateEditFn& fn, bool inHistory, bool marksDirty)
{
    const ProjectState previous = current.state;
    const auto reported = fn (current.state);
    if (gestureActive) fn (gestureBase.state);
    if (inHistory)
    {
        for (auto& s : undoStack) fn (s.snapshot.state);
        for (auto& s : redoStack) fn (s.snapshot.state);
    }
    if (marksDirty)
    {
        current.serial = ++serialCounter;
        if (inHistory) savedSerial = 0; // no stored state equals the saved one any more
    }
    const auto selection = current.selection;
    publish (previous, reported, DocumentChange::Kind::Amend, marksDirty, selection, current.activeTrack);
}

juce::String Session::undoName() const
{
    if (gestureActive) return gestureName;
    return undoStack.empty() ? juce::String() : undoStack.back().name;
}

juce::String Session::redoName() const { return redoStack.empty() ? juce::String() : redoStack.back().name; }

bool Session::undo()
{
    if (gestureActive)
    {
        cancelGesture();
        return true;
    }
    if (undoStack.empty()) return false;
    Step step = std::move (undoStack.back());
    undoStack.pop_back();
    Snapshot old = std::move (current);
    current = std::move (step.snapshot);
    redoStack.push_back ({ step.name, old });
    publish (old.state, {}, DocumentChange::Kind::Undo, true, old.selection, old.activeTrack);
    return true;
}

bool Session::redo()
{
    if (gestureActive || redoStack.empty()) return false;
    Step step = std::move (redoStack.back());
    redoStack.pop_back();
    Snapshot old = std::move (current);
    current = std::move (step.snapshot);
    undoStack.push_back ({ step.name, old });
    publish (old.state, {}, DocumentChange::Kind::Redo, true, old.selection, old.activeTrack);
    return true;
}

void Session::clearUndoHistory()
{
    undoStack.clear();
    redoStack.clear();
    listeners.call ([] (SessionListener& l) { l.undoStateChanged(); });
}

void Session::setActiveTrack (TrackId id)
{
    if (id == current.activeTrack || document().findTrack (id) == nullptr) return;
    current.activeTrack = id;
    // Editing always refers to the active track: notes selected on the track that was active do not stay
    // selected behind the user's back.
    std::set<NoteId> kept;
    if (const auto* t = document().findTrack (id))
        for (const auto& n : t->notes)
            if (current.selection.count (n.id) != 0) kept.insert (n.id);
    const bool selectionChangedNow = kept.size() != current.selection.size();
    current.selection = std::move (kept);
    listeners.call ([] (SessionListener& l) { l.activeTrackChanged(); });
    if (selectionChangedNow) listeners.call ([] (SessionListener& l) { l.selectionChanged(); });
}

void Session::setSelection (std::set<NoteId> ids)
{
    if (ids == current.selection) return;
    current.selection = std::move (ids);
    bool a = false, b = false;
    normalise (a, b);
    listeners.call ([] (SessionListener& l) { l.selectionChanged(); });
}

void Session::selectNote (NoteId id, bool addToSelection)
{
    auto ids = addToSelection ? current.selection : std::set<NoteId>();
    ids.insert (id);
    setSelection (std::move (ids));
}

void Session::toggleNoteSelected (NoteId id)
{
    auto ids = current.selection;
    if (ids.erase (id) == 0) ids.insert (id);
    setSelection (std::move (ids));
}

void Session::clearSelection() { setSelection ({}); }

void Session::selectAll (TrackId id)
{
    std::set<NoteId> ids;
    if (const auto* t = document().findTrack (id))
        for (const auto& n : t->notes) ids.insert (n.id);
    setSelection (std::move (ids));
}

void Session::setSnap (const SnapSettings& s)
{
    if (s == snapSettings) return;
    snapSettings = s;
    listeners.call ([] (SessionListener& l) { l.editSettingsChanged(); });
}

void Session::markSaved()
{
    if (gestureActive) endGesture();
    savedSerial = current.serial;
    listeners.call ([] (SessionListener& l) { l.undoStateChanged(); });
}

void Session::reset (ProjectState newState, TrackId activeTrack, std::set<NoteId> selection)
{
    gestureActive = false;
    gestureBase = {};
    undoStack.clear();
    redoStack.clear();
    const Snapshot old = std::move (current);
    current = {};
    current.state = std::move (newState);
    current.activeTrack = activeTrack;
    current.selection = std::move (selection);
    current.serial = ++serialCounter;
    savedSerial = current.serial;
    publish (old.state, {}, DocumentChange::Kind::Reset, true, old.selection, old.activeTrack);
}
} // namespace vm
