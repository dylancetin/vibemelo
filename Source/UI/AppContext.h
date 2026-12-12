// What every UI component gets passed: the engine, the shared view state of the note editor, and the command
// table. This header is the contract between the UI areas (Shell, NoteEditor, Panels); changes must be additive.
#pragma once
#include "Core/Edit/Edit.h"
#include "Engine/Engine.h"
#include "UI/Theme.h"
#include <functional>
#include <juce_gui_basics/juce_gui_basics.h>
#include <map>

namespace vm::ui
{
/** The editing tools. The first group works on notes in the note editor; Scroll and Zoom are navigation tools. */
enum class Tool
{
    Main,            // context-sensitive: middle of a note = pitch + time move, ends = stretch, top edge = separation; double-click splits
    Pitch,           // drag notes vertically (snapped; fine with a modifier); double-click snaps to the nearest target
    PitchModulation, // drag vertically to scale vibrato / fast movement
    PitchDrift,      // drag vertically to scale slow drift
    Formant,         // drag vertically to shift formants
    Amplitude,       // drag vertically to change level; double-click toggles mute
    Fade,            // drag at a note's start / end to set fade in / out
    Timing,          // drag horizontally to move; drag ends to stretch
    TimeHandle,      // click inside a note to add a warp handle, drag handles
    AttackSpeed,     // drag vertically at a note start
    Separation,      // double-click to split, drag a boundary to move it, double-click a boundary to merge
    Scroll,
    Zoom
};

/**
    Shared, observable view state of the note editor: what part of the timeline and pitch range is visible, the
    current tool and display options. The note canvas, rulers, lanes, the tempo lane, the toolbar and the track
    overview all read and write this one object, so they stay aligned. Message thread only.
    Listen with addChangeListener (it is a juce::ChangeBroadcaster; changes are sent synchronously).
*/
class EditorViewState : public juce::ChangeBroadcaster
{
public:
    // ---- time axis: x = (seconds - viewStart) * pixelsPerSecond, relative to the left edge of the note canvas
    double viewStart = 0.0;         // timeline seconds at the canvas' left edge (may be slightly negative)
    double pixelsPerSecond = 120.0; // 4 .. 4000
    // ---- pitch axis: y of a pitch = (viewTopPitch - midi) * pixelsPerSemitone, relative to the canvas' top edge;
    //      a row for semitone m spans m - 0.5 .. m + 0.5
    double viewTopPitch = 76.0;     // fractional MIDI note at the canvas' top edge
    double pixelsPerSemitone = 22.0; // 6 .. 120

    Tool tool = Tool::Main;
    bool showPitchCurves = true;
    bool showReferenceTracks = true;
    bool showChordLane = true;
    bool showTempoLane = false;
    bool followPlayhead = true;
    bool auditionOnEdit = true; // play a note when it is clicked / while it is dragged

    double xForTime (double seconds) const { return (seconds - viewStart) * pixelsPerSecond; }
    double timeForX (double x) const { return viewStart + x / pixelsPerSecond; }
    double yForPitch (double midi) const { return (viewTopPitch - midi) * pixelsPerSemitone; }
    double pitchForY (double y) const { return viewTopPitch - y / pixelsPerSemitone; }

    /** Call after changing any field. */
    void changed() { sendSynchronousChangeMessage(); }

    void setTool (Tool t) { if (tool != t) { tool = t; changed(); } }
    void setTimeRange (double start, double pps)
    {
        viewStart = start;
        pixelsPerSecond = juce::jlimit (4.0, 4000.0, pps);
        changed();
    }
    void setPitchRange (double topPitch, double pps)
    {
        pixelsPerSemitone = juce::jlimit (6.0, 120.0, pps);
        viewTopPitch = juce::jlimit (12.0, 132.0, topPitch);
        changed();
    }
    /** Zooms the time axis by factor around the given canvas x. */
    void zoomTime (double factor, double anchorX)
    {
        const double t = timeForX (anchorX);
        const double pps = juce::jlimit (4.0, 4000.0, pixelsPerSecond * factor);
        setTimeRange (t - anchorX / pps, pps);
    }
    void zoomPitch (double factor, double anchorY)
    {
        const double p = pitchForY (anchorY);
        const double pps = juce::jlimit (6.0, 120.0, pixelsPerSemitone * factor);
        setPitchRange (p + anchorY / pps, pps);
    }
};

/** Everything the user can trigger from menus, shortcuts, toolbar buttons and context menus. */
enum class Command
{
    // file (standalone)
    NewProject, OpenProject, SaveProject, SaveProjectAs, ImportAudio, ExportAudio, AudioSettings,
    // edit
    Undo, Redo, Cut, Copy, Paste, Delete, SelectAll, DeselectAll, InvertSelection,
    SelectSamePitch, SelectSamePitchClass, SelectEdited,
    // notes
    SplitAtPlayhead, MergeNotes, ToggleMute, NudgePitchUp, NudgePitchDown, NudgeOctaveUp, NudgeOctaveDown,
    ResetPitchCenter, ResetPitchModulation, ResetPitchDrift, ResetFormants, ResetAmplitude, ResetFades,
    ResetTiming, ResetTimeHandles, ResetAttackSpeed, ResetAll,
    // macros and editors
    CorrectPitchMacro, QuantizeTimeMacro, LevelingMacro, SibilantBalance,
    DetectKey, DetectChords, DetectTempo, EditScale, EditTempo,
    // transport
    PlayStop, Stop, GoToStart, GoToEnd, ToggleCycle, CycleFromSelection, ToggleTransfer,
    // view
    ZoomInTime, ZoomOutTime, ZoomInPitch, ZoomOutPitch, ZoomToFit, ZoomToSelection,
    ToggleInspector, ToggleTrackList, ToggleChordLane, ToggleTempoLane, TogglePitchCurves, ToggleReferenceTracks,
    ToggleFollowPlayhead,
    // tracks
    AddTrack, RemoveTrack, ReanalyseMelodic, ReanalysePercussive, ReanalyseUniversal,
    // tools
    ToolMain, ToolPitch, ToolPitchModulation, ToolPitchDrift, ToolFormant, ToolAmplitude, ToolFade, ToolTiming,
    ToolTimeHandle, ToolAttackSpeed, ToolSeparation, ToolScroll, ToolZoom
};

/**
    Command table. Whoever implements a command registers a handler; whoever offers it (menu, button, shortcut)
    calls perform / isEnabled / isTicked. A command without a handler is disabled. Message thread only.
*/
class Commands
{
public:
    struct Handler
    {
        std::function<void()> perform;
        std::function<bool()> enabled; // empty = always enabled
        std::function<bool()> ticked;  // empty = not a toggle
    };

    void set (Command c, std::function<void()> perform, std::function<bool()> enabled = {}, std::function<bool()> ticked = {})
    {
        handlers[c] = { std::move (perform), std::move (enabled), std::move (ticked) };
    }
    bool has (Command c) const { return handlers.count (c) != 0; }
    bool isEnabled (Command c) const
    {
        const auto it = handlers.find (c);
        return it != handlers.end() && it->second.perform && (! it->second.enabled || it->second.enabled());
    }
    bool isTicked (Command c) const
    {
        const auto it = handlers.find (c);
        return it != handlers.end() && it->second.ticked && it->second.ticked();
    }
    /** Returns false if the command has no handler or is disabled. */
    bool perform (Command c) const
    {
        if (! isEnabled (c)) return false;
        handlers.at (c).perform();
        return true;
    }

private:
    std::map<Command, Handler> handlers;
};

/** Passed by reference to every component; owned by the plugin editor. */
struct AppContext
{
    Engine& engine;
    Session& session;
    bool standalone = false;
    EditorViewState view;
    Commands commands;

    AppContext (Engine& e, bool isStandalone) : engine (e), session (e.session()), standalone (isStandalone) {}

    /** The track being edited, or null. */
    const Track* activeTrack() const { return session.document().findTrack (session.activeTrackId()); }
    /** Selected note ids of the active track as the vector the edit functions take. */
    edit::NoteIds selectedNotes() const
    {
        const auto& s = session.selection();
        return edit::NoteIds (s.begin(), s.end());
    }
};
} // namespace vm::ui
