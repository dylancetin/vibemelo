// Session: the document being edited plus the editing state that outlives the editor window.
#pragma once
#include "EngineTypes.h"
#include <juce_data_structures/juce_data_structures.h>
#include <juce_events/juce_events.h>
#include <functional>
#include <set>

namespace vm
{
enum class PitchSnap
{
    Off,
    Semitone, // nearest semitone of the tuning
    Scale     // nearest degree of the document's scale
};

/** How dragging notes snaps. Kept in the session so it survives closing the editor; saved with the project. */
struct SnapSettings
{
    PitchSnap pitchSnap = PitchSnap::Semitone;
    bool timeSnap = true;
    double gridBeats = 0.25; // grid step in quarter notes (0.25 = sixteenth); 0 = follow the zoom level
    bool gridTriplets = false;

    bool operator== (const SnapSettings& o) const
    {
        return pitchSnap == o.pitchSnap && timeSnap == o.timeSnap && gridBeats == o.gridBeats && gridTriplets == o.gridTriplets;
    }
};

/** Describes one change of the document, so that listeners can repaint as little as possible. */
struct DocumentChange
{
    enum class Kind
    {
        Edit,    // perform()
        Gesture, // updateGesture() / cancelGesture(): many of these per second while dragging
        Undo,
        Redo,
        Amend,   // a change that is not an undo step: analysis finished, host tempo followed, ...
        Reset    // a different project was loaded or created: everything changed
    };
    Kind kind = Kind::Edit;

    /** Timeline ranges per track whose notes (and therefore audio) changed. A whole track is [0, max double). */
    std::vector<TrackRange> ranges;
    bool trackListChanged = false;       // tracks added, removed, reordered, or a track's audio / analysis replaced
    bool trackPropertiesChanged = false; // name, colour, gain, pan, mute, solo, reference flag, algorithm, offset
    bool contextChanged = false;         // tempo map, scale, tuning or chords
    bool masterLevelChanged = false;     // ProjectState::masterGainDb

    bool affectsTrack (TrackId id) const
    {
        for (const auto& r : ranges)
            if (r.track == id) return true;
        return false;
    }
    bool isEmpty() const { return ranges.empty() && ! trackListChanged && ! trackPropertiesChanged && ! contextChanged && ! masterLevelChanged; }
};

/**
    Receives everything a UI needs to stay in sync. All callbacks arrive on the message thread.
    Register with Session::addListener(); the Engine reports its own state (transport, analysis, rendering,
    export) through the same interface.
*/
class SessionListener
{
public:
    virtual ~SessionListener() = default;

    /** The document changed. Read it from Session::document(). */
    virtual void documentChanged (const DocumentChange&) {}
    /** The note selection changed. */
    virtual void selectionChanged() {}
    /** The active track changed. */
    virtual void activeTrackChanged() {}
    /** Snap settings changed. */
    virtual void editSettingsChanged() {}
    /** canUndo / canRedo / their names or the dirty flag changed. */
    virtual void undoStateChanged() {}
    /** Play state, cycle, transfer arm / recording state or host connection changed (not the position: poll
        Engine::position() from a timer while Engine::isPlaying()). */
    virtual void transportChanged() {}
    /** An import / analysis job started, progressed or finished. See Engine::jobs(). */
    virtual void analysisProgressChanged() {}
    /** The amount of audio waiting to be re-rendered changed, or re-rendered audio arrived. See Engine::pendingRenderWork(). */
    virtual void renderProgressChanged() {}
    /** An export progressed or finished. See Engine::exportProgress(). */
    virtual void exportProgressChanged() {}
    /** The project file path or name changed (after load, save as, new). */
    virtual void projectFileChanged() {}
};

/**
    Owns the vm::Document and the editing state: active track, note selection, snap settings and a free-form
    ValueTree for whatever else the UI wants to keep (zoom, scroll position, current tool). It lives in the
    processor, so it survives closing and reopening the editor window.

    THREADING: everything in this class is for the message thread only. Other threads never touch the
    document; the engine hands them immutable copies.

    Editing: every change of the document goes through perform() (one undo step) or through a gesture
    (beginGesture / updateGesture... / endGesture: one undo step for a whole mouse drag, with the audio following
    while dragging). Undo steps are snapshots: copying a Document is cheap because audio and analysis are
    shared pointers.
*/
class Session
{
public:
    /** Mutates the document and reports what needs re-rendering (see RenderRanges; `return {};` is fine for
        note edits). Must not keep references to the document. */
    using EditFn = std::function<RenderRanges (Document&)>;
    /** Same, with access to the engine's per-track extras. */
    using StateEditFn = std::function<RenderRanges (ProjectState&)>;

    Session();
    ~Session();

    // ---- reading ----
    const Document& document() const noexcept { return current.state.doc; }
    const ProjectState& state() const noexcept { return current.state; }
    /** Engine-side extras of a track (source file, transferred regions); null if there are none. */
    const TrackExtra* trackExtra (TrackId) const;

    // ---- editing ----
    /** Applies an edit as one named undo step and notifies listeners. Returns false (and records nothing) if
        the edit changed nothing. Ends a gesture in progress first. */
    bool perform (const juce::String& name, const EditFn&);
    bool performOnState (const juce::String& name, const StateEditFn&);

    /** Starts a drag. The document as it is now becomes the gesture's base state. */
    void beginGesture (const juce::String& name);
    /** Replaces the document by "base state + this edit" (not accumulated: each update starts again from the
        base state, so pass the total change since the drag started). Listeners get documentChanged with kind
        Gesture and the audio is re-rendered at once. Ignored if no gesture is active. */
    void updateGesture (const EditFn&);
    /** Ends the drag. Records one undo step with the name given to beginGesture, unless nothing changed. */
    void endGesture();
    /** Ends the drag and restores the base state. */
    void cancelGesture();
    bool isGestureActive() const noexcept { return gestureActive; }

    /** Changes the document without an undo step (for results of background work, not for user edits).
        inHistory: also apply to every stored undo / redo state so that undo does not bring back the old data. */
    void amend (const StateEditFn&, bool inHistory = false, bool marksDirty = true);

    // ---- undo ----
    bool canUndo() const noexcept { return ! undoStack.empty() || gestureActive; }
    bool canRedo() const noexcept { return ! redoStack.empty(); }
    /** Name of the step undo() would revert, e.g. for an "Undo Move Notes" menu item. Empty if none. */
    juce::String undoName() const;
    juce::String redoName() const;
    /** Undoes one step (a gesture in progress is cancelled instead). Also restores the selection. */
    bool undo();
    bool redo();
    void clearUndoHistory();

    // ---- selection and active track ----
    TrackId activeTrackId() const noexcept { return current.activeTrack; }
    const Track* activeTrack() const { return document().findTrack (current.activeTrack); }
    /** Makes another track the one being edited. Notes of other tracks are dropped from the selection. */
    void setActiveTrack (TrackId);

    /** Selected notes (ids are unique in the whole document, so a selection may span tracks). */
    const std::set<NoteId>& selection() const noexcept { return current.selection; }
    bool isSelected (NoteId id) const { return current.selection.count (id) != 0; }
    void setSelection (std::set<NoteId>);
    void selectNote (NoteId, bool addToSelection);
    void toggleNoteSelected (NoteId);
    void clearSelection();
    /** All notes of a track. */
    void selectAll (TrackId);

    // ---- other editing state ----
    const SnapSettings& snap() const noexcept { return snapSettings; }
    void setSnap (const SnapSettings&);
    /** Free-form state the UI wants to keep across editor instances and in the project file (zoom, scroll,
        tool, ...). Add properties and children as needed; the session does not interpret it. */
    juce::ValueTree& uiState() noexcept { return uiStateTree; }

    // ---- dirty tracking ----
    /** True if the document differs from what was last saved / loaded. Undoing back to the saved state clears it. */
    bool isDirty() const noexcept { return current.serial != savedSerial; }
    void markSaved();

    /** Replaces everything (project load / new project). Clears the undo history; not dirty afterwards. */
    void reset (ProjectState newState, TrackId activeTrack = 0, std::set<NoteId> selection = {});

    // ---- listeners ----
    void addListener (SessionListener* l) { listeners.add (l); }
    void removeListener (SessionListener* l) { listeners.remove (l); }
    /** For the engine: calls fn on every listener. */
    void notify (const std::function<void (SessionListener&)>& fn) { listeners.call (fn); }

    /** For the engine: called on every document change before the listeners, so that listeners see an engine
        that already knows the new document. */
    std::function<void (const DocumentChange&)> engineHook;

private:
    struct Snapshot
    {
        ProjectState state;
        std::set<NoteId> selection;
        TrackId activeTrack = 0;
        std::uint64_t serial = 0;
    };
    struct Step
    {
        juce::String name;
        Snapshot snapshot;
    };

    static DocumentChange describe (const ProjectState& before, const ProjectState& after, const RenderRanges& reported, DocumentChange::Kind);
    static bool statesEqual (const ProjectState&, const ProjectState&);
    /** Keeps selection / active track / extras valid for the current document. Returns flags of what it changed. */
    void normalise (bool& selectionChanged, bool& activeChanged);
    void publish (const ProjectState& before, const RenderRanges& reported, DocumentChange::Kind, bool undoChanged,
                  const std::set<NoteId>& oldSelection, TrackId oldActive);
    void pushUndo (Step);

    Snapshot current;
    std::vector<Step> undoStack, redoStack;
    bool gestureActive = false;
    juce::String gestureName;
    Snapshot gestureBase;
    std::uint64_t serialCounter = 0, savedSerial = 0;
    SnapSettings snapSettings;
    juce::ValueTree uiStateTree { "UI" };
    juce::ListenerList<SessionListener> listeners;
};
} // namespace vm
