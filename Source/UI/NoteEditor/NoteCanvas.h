// The note canvas: draws the notes of the active track on the pitch / time grid and turns mouse and keyboard
// input into selections and edit gestures. Internal to Source/UI/NoteEditor; hosted by NoteEditorPanel.
#pragma once
#include "UI/AppContext.h"
#include "UI/NoteEditor/EditorCommon.h"
#include "UI/NoteEditor/NoteGeometry.h"

namespace vm::ui::noteeditor
{
/** Wheel / trackpad navigation shared by the canvas and the rulers. position is relative to the canvas.
    Plain wheel scrolls (vertical wheel = pitch, horizontal wheel or Shift = time), Ctrl / Cmd zooms time and
    Alt zooms pitch around the pointer. */
void wheelNavigate (AppContext&, juce::Point<float> position, const juce::ModifierKeys&, const juce::MouseWheelDetails&,
                    juce::Rectangle<int> canvasSize);

class NoteCanvas : public juce::Component, private juce::Timer
{
public:
    explicit NoteCanvas (AppContext&);
    ~NoteCanvas() override;

    // ---- notifications from the panel (which listens to the session and the view) ----
    void documentChanged (const DocumentChange&);
    void selectionChanged();
    void activeTrackChanged();
    /** Snap settings or display options changed. */
    void settingsChanged();
    void viewChanged();
    void setPlayhead (double seconds);
    void jobsChanged();
    void renderProgressChanged();
    void setFileDragHover (bool);

    /** True while a mouse drag is in progress (the panel does not follow the playhead then). */
    bool isDragging() const { return drag.kind != DragKind::None; }
    /** Scrolls so that a stretch of time / a pitch is visible. */
    void reveal (double startSeconds, double endSeconds, double midiPitch);

    /** Milliseconds the last few paints took (for tuning; see VIBEMELO_PAINT_STATS). */
    double lastPaintMs() const { return paintMs; }

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float scaleFactor) override;
    bool keyPressed (const juce::KeyPress&) override;
    void modifierKeysChanged (const juce::ModifierKeys&) override;

private:
    enum class Zone { None, Body, StartEdge, EndEdge, Top, Separation, Handle };
    struct Hit
    {
        int index = -1; // note index in the active track
        NoteId id = 0;
        Zone zone = Zone::None;
        int handle = -1;     // Zone::Handle
        NoteId sepLeft = 0;  // Zone::Separation: the note left of the boundary
        NoteId sepRight = 0;
        bool operator== (const Hit& o) const { return id == o.id && zone == o.zone && handle == o.handle && sepLeft == o.sepLeft; }
    };
    enum class DragKind
    {
        None, Pending, // Pending: a click that may become a drag
        RubberBand, MoveUndecided, MovePitch, MoveTime, StretchStart, StretchEnd, Separation,
        PitchModulation, PitchDrift, Formant, Amplitude, FadeIn, FadeOut, TimeHandle, AttackSpeed, Scroll, Zoom
    };
    struct Drag
    {
        DragKind kind = DragKind::None;
        DragKind intended = DragKind::None; // what Pending turns into once the pointer has moved
        Hit hit;
        TrackId track = 0;
        edit::NoteIds notes;
        juce::Point<float> pressPos, lastPos;
        juce::ModifierKeys mods;
        double pressTime = 0.0, pressPitch = 0.0;
        double edgeTime = 0.0;         // original time of the dragged edge / boundary / handle
        double anchorStart = 0.0, anchorEnd = 0.0;
        double viewStart = 0.0, viewTop = 0.0;
        std::set<NoteId> baseSelection; // rubber band: what was selected before
        bool gesture = false;           // a session gesture was begun
        bool cancelled = false;         // Escape: ignore the rest of this drag
        bool collapseOnClick = false;   // plain click on one note of a multi-selection
        bool addHandle = false;         // TimeHandle: the press created a handle
        int lastSemitone = 0;
    };

    // ---- drawing ----
    void paintBackground (juce::Graphics&, juce::Rectangle<int> clip);
    void paintTrackNotes (juce::Graphics&, juce::Rectangle<int> clip, const Track&, const std::vector<float>& pitches, bool reference);
    void paintPitchCurves (juce::Graphics&, juce::Rectangle<int> clip, const Track&);
    void paintOverlays (juce::Graphics&, juce::Rectangle<int> clip, const Track&);
    void paintReadout (juce::Graphics&);
    void paintStatus (juce::Graphics&);
    /** Fills the scratch outline of a note between two x positions. Returns the number of columns. */
    int buildOutline (const Track&, const Note&, float centreY, float clipLeft, float clipRight);
    juce::Rectangle<int> noteBounds (const Note&, float displayPitch) const;
    juce::Rectangle<int> statusBounds() const;
    void repaintTimeRange (double start, double end);
    void repaintNote (NoteId);
    std::pair<int, int> visibleNotes (const Track&, double startSeconds, double endSeconds) const;

    // ---- interaction ----
    using juce::Component::hitTest;
    Hit hitTest (juce::Point<float>) const;
    void updateHover (juce::Point<float>, const juce::ModifierKeys&);
    juce::MouseCursor cursorFor (const Hit&) const;
    void beginNoteDrag (const juce::MouseEvent&, const Hit&);
    void continueDrag (juce::Point<float>, const juce::ModifierKeys&);
    void applyEdit (juce::Point<float>, const juce::ModifierKeys&);
    void updateRubberBand (juce::Point<float>);
    void startGesture (const juce::String& name);
    void finishDrag (bool cancel);
    void setReadout (const juce::String&, juce::Point<float> near);
    void showContextMenu (const Hit&);
    /** What a double-click on a note does with the given tool. */
    void doubleClickNote (const Hit&, juce::Point<float>, Tool);
    void stepSelection (int direction);
    void nudge (int steps, bool octave);
    void audition (NoteId);
    void timerCallback() override;
    float displayPitchOf (int index) const;
    const Note* noteAt (int index) const;
    float bandHalfHeight() const;

    AppContext& ctx;
    NoteGeometryCache geometry;
    std::vector<float> activePitches;                      // display pitch per note of the active track
    std::map<TrackId, std::vector<float>> referencePitches; // same for reference tracks, built on demand
    std::set<NoteId> shownSelection;
    double playhead = 0.0;
    Hit hover;
    Drag drag;
    juce::Rectangle<float> rubberBand;
    juce::String readout;
    juce::Rectangle<int> readoutBounds;
    NoteId focusNote = 0;         // where keyboard navigation continues from
    NoteId pendingAudition = 0;
    bool fileHover = false;
    int changesSincePrune = 0;
    double paintMs = 0.0;
    bool paintStats = false;

    // scratch buffers reused by every paint
    std::vector<float> outlineX, outlineHalf;
    juce::Path scratchPath;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoteCanvas)
};
} // namespace vm::ui::noteeditor
