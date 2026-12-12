// Helpers shared by the parts of the note editor: snap settings as the edit layer wants them, the grid to draw
// at the current zoom, view limits. Internal to Source/UI/NoteEditor.
#pragma once
#include "UI/AppContext.h"

namespace vm::ui::noteeditor
{
// ---- properties this editor keeps in editorState() -----------------------------------------------
namespace ids
{
    inline const juce::Identifier viewStart { "viewStart" }, pixelsPerSecond { "pixelsPerSecond" }, viewTopPitch { "viewTopPitch" },
        pixelsPerSemitone { "pixelsPerSemitone" }, tool { "tool" }, showPitchCurves { "showPitchCurves" },
        showReferenceTracks { "showReferenceTracks" }, showChordLane { "showChordLane" }, showTempoLane { "showTempoLane" },
        followPlayhead { "followPlayhead" }, auditionOnEdit { "auditionOnEdit" },
        /** Track the stored view was chosen for (so reopening the editor does not re-fit it). */
        viewTrack { "viewTrack" },
        /** bool: pitch snap is chord based. The session's SnapSettings only know off / semitone / scale; chord snap
            is stored as SnapSettings::pitchSnap == Scale plus this flag, so code that only reads the session
            falls back to scale snap. */
        pitchSnapChord { "pitchSnapChord" },
        /** int (PitchLabels). */
        pitchLabels { "pitchLabels" };
}

enum class PitchLabels { NoteNames, Degrees };

/** Where the note editor keeps its properties: the child "NoteEditor" of Session::uiState() (created on demand),
    so they cannot clash with what other parts of the UI store there. */
juce::ValueTree editorState (AppContext&);

/** The pitch snap mode for edit functions: the session's setting plus the chord flag. */
edit::PitchSnap pitchSnapMode (AppContext&);
/** Accepts Off, Semitone, Scale and ChordTones. */
void setPitchSnapMode (AppContext&, edit::PitchSnap);
PitchLabels pitchLabels (AppContext&);
void setPitchLabels (AppContext&, PitchLabels);

/** The grid notes snap to: SnapSettings::gridBeats, or the finest subdivision that is comfortably visible when
    gridBeats is 0 (follow the zoom). */
edit::Grid snapGrid (const AppContext&);
/** Time snapping with the modifier for fine movement (Alt) taken into account. */
bool timeSnapActive (const AppContext&, const juce::ModifierKeys&);
double snapTime (const AppContext&, double seconds, const juce::ModifierKeys&);

/** Grid lines to draw for the visible stretch of time, thinned out to what the zoom can show. */
struct VisibleGrid
{
    std::vector<edit::GridLine> lines; // bar lines (every barStep-th), beats and subdivisions as far as visible
    int barStep = 1;
    bool beats = false, subdivisions = false;
};
VisibleGrid visibleGrid (const AppContext&, double widthPixels);

/** Width in pixels of one bar / one beat of the signature at the middle of the view. */
double barPixels (const AppContext&, double widthPixels);
double beatPixels (const AppContext&, double widthPixels);

/** Timeline end of the document, at least a few seconds so that an empty project has a canvas. */
double documentEnd (const AppContext&);

/** Keeps the view inside sensible limits for a canvas of the given size (does not notify). */
void constrainView (AppContext&, double canvasWidth, double canvasHeight);

/** Position a note is drawn at when it has no pitch of its own (sibilants, noise): the pitch of the nearest
    pitched neighbour. One entry per note of the track. */
std::vector<float> displayPitches (const Track&);

juce::String toolName (Tool);
/** "A3 +12 ct". */
juce::String pitchReadout (const Document&, double midi);
/** "♯" / "♭" in place of the ASCII accidentals of the edit layer. */
juce::String prettyAccidentals (const std::string&);

inline bool fineModifier (const juce::ModifierKeys& m) { return m.isAltDown(); }
} // namespace vm::ui::noteeditor
