// Time ruler, pitch ruler and the snap button in the corner between them. Internal to Source/UI/NoteEditor.
#pragma once
#include "UI/AppContext.h"
#include "UI/NoteEditor/EditorCommon.h"

namespace vm::ui::noteeditor
{
/** The menu with the pitch snap modes and the label style of the pitch ruler. */
void showSnapMenu (AppContext&, juce::Component& target);

/** Bars and beats above the canvas, with the cycle range and the playhead. Click or drag locates, dragging in
    the lower half sets the cycle range, double-click toggles the cycle. */
class TimeRuler : public juce::Component
{
public:
    explicit TimeRuler (AppContext&);
    void setPlayhead (double seconds);
    /** Size of the note canvas (for wheel navigation, which zooms around the pointer). */
    std::function<juce::Rectangle<int>()> canvasSize;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    enum class Mode { None, Locate, CyclePending, Cycle };
    AppContext& ctx;
    double playhead = 0.0;
    Mode mode = Mode::None;
    float pressX = 0.0f;
    double pressTime = 0.0;
};

/** Note names left of the canvas. Drag scrolls, Ctrl / Cmd / Alt-drag and the wheel zoom, a click selects the
    notes on that pitch, right-click opens the snap menu. */
class PitchRuler : public juce::Component
{
public:
    explicit PitchRuler (AppContext&);
    std::function<juce::Rectangle<int>()> canvasSize;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    AppContext& ctx;
    bool dragged = false;
    int lastZoomOffset = 0;
    double pressTop = 0.0, pressPitch = 0.0;
};

/** Shows the pitch snap mode; a click opens the snap menu. */
class SnapButton : public juce::Component
{
public:
    explicit SnapButton (AppContext& c) : ctx (c) { setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { showSnapMenu (ctx, *this); }
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }

private:
    AppContext& ctx;
};

/** Caption left of a lane. */
class LaneHeader : public juce::Component
{
public:
    explicit LaneHeader (juce::String t) : text (std::move (t)) { setInterceptsMouseClicks (false, false); }
    void paint (juce::Graphics&) override;

private:
    juce::String text;
};
} // namespace vm::ui::noteeditor
