// Key lane and chord lane above the note canvas. Internal to Source/UI/NoteEditor.
#pragma once
#include "UI/AppContext.h"
#include "UI/NoteEditor/EditorCommon.h"

namespace vm::ui::noteeditor
{
/** Shows the document's key (and tuning, when it is not the default). Click opens the scale editor if the
    command has a handler; the context menu changes tonic and scale directly. */
class KeyLane : public juce::Component
{
public:
    explicit KeyLane (AppContext&);
    std::function<juce::Rectangle<int>()> canvasSize;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    juce::Rectangle<int> labelBounds() const;
    void showMenu();
    AppContext& ctx;
};

/** The chord track: one cell per chord. Double-click edits a symbol in place (or adds a chord on empty
    space), the boundaries can be dragged, the context menu splits, merges and removes. */
class ChordLane : public juce::Component
{
public:
    explicit ChordLane (AppContext&);
    ~ChordLane() override;
    std::function<juce::Rectangle<int>()> canvasSize;
    /** The document changed: drop an editor that may point at a chord that is gone. */
    void documentChanged();
    /** The time axis moved: keep an open editor on its chord. */
    void viewChanged();

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    enum class Part { None, Body, Start, End };
    struct Hit
    {
        int index = -1;
        Part part = Part::None;
    };
    using juce::Component::hitTest;
    Hit hitTest (float x) const;
    juce::Rectangle<float> cellBounds (const ChordEvent&) const;
    double beatAt (float x) const;
    void openEditor (int index, double startBeat, double endBeat);
    void closeEditor (bool commit);
    void showMenu (const Hit&, float x);

    AppContext& ctx;
    Hit hover, pressed;
    bool gesture = false;
    std::unique_ptr<juce::TextEditor> editor;
    int editIndex = -1; // -1 while the editor creates a new chord on [editStart, editEnd)
    double editStart = 0.0, editEnd = 0.0;
    bool closing = false;
};
} // namespace vm::ui::noteeditor
