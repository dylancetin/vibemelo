// Small controls shared by the shell's bars and the track list.
#pragma once
#include "UI/Shell/CommandInfo.h"
#include "UI/Shell/Icons.h"

namespace vm::ui
{
/** A flat button showing an icon, a text, or both. Toggle buttons are tinted with the accent while on. */
class IconButton : public juce::Button
{
public:
    explicit IconButton (Icon i = Icon::None, const juce::String& text = {});

    void setIcon (Icon i);
    void setText (const juce::String& t);
    /** Colour of the icon / text while the button is on (default: accent). */
    void setOnColour (juce::Colour c) { onColour = c; repaint(); }
    /** Draws a filled background even when idle (for buttons that should read as a control, not a glyph). */
    void setFilled (bool f) { filled = f; repaint(); }
    /** The one emphasised action of a view: filled with the accent. */
    void setPrimary (bool p) { primary = p; repaint(); }
    void setIconSize (float s) { iconSize = s; repaint(); }
    /** Width the button wants for its content at a given height. */
    int idealWidth (int height) const;

    /** Binds the button to a command: click performs it, tooltip names it and its shortcut, and refresh()
        updates the enabled and toggle state from the command table. */
    void bind (Commands& commands, Command c);
    void refresh();

    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    Icon icon;
    juce::String label;
    juce::Colour onColour = theme::accent;
    bool filled = false, primary = false;
    float iconSize = 18.0f;
    Commands* boundCommands = nullptr;
    Command boundCommand {};
};

/** A button that looks like a combo box: caption text plus a chevron. onClick should show a popup menu. */
class DropButton : public juce::Button
{
public:
    explicit DropButton (Icon i = Icon::None);
    void setText (const juce::String& t);
    void setDimmed (bool d) { dimmed = d; repaint(); }
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    Icon icon;
    juce::String text;
    bool dimmed = false;
};

/**
    A value read-out that is edited by dragging vertically (Shift = fine) or by clicking and typing.
    The owner provides the text and reacts to the callbacks; the field keeps no value of its own.
*/
class ValueField : public juce::Component, public juce::SettableTooltipClient
{
public:
    ValueField();

    void setCaption (const juce::String& c);
    /** Text shown; mixed draws it dimmed (several selected notes with different values). */
    void setValueText (const juce::String& t, bool mixed = false);
    void setActive (bool a);
    bool isActive() const { return active; }
    bool isBeingEdited() const { return editor != nullptr || dragging; }

    std::function<void()> onDragStart;
    /** Total drag distance since the mouse went down, in "steps" (pixels up, scaled down while Shift is held). */
    std::function<void (double steps)> onDrag;
    std::function<void()> onDragEnd;
    /** Text typed by the user. */
    std::function<void (const juce::String&)> onTextEntered;
    /** Text put into the editor when typing starts (default: the value text). */
    std::function<juce::String()> textForEditing;
    std::function<void()> onDoubleClick;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    void beginTyping();
    void endTyping (bool commit, bool refocus = false);

    juce::String caption, valueText;
    bool mixed = false, active = false, dragging = false;
    double dragSteps = 0.0;
    int lastDragY = 0;
    std::unique_ptr<juce::TextEditor> editor;
};

/** Thin vertical or horizontal line between two areas that can be dragged to resize them. */
class Splitter : public juce::Component
{
public:
    Splitter();
    std::function<void()> onDragStart;
    std::function<void (int deltaX)> onDrag;
    std::function<void()> onDoubleClick;

    void paint (juce::Graphics&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override { repaint(); }
    void mouseDoubleClick (const juce::MouseEvent&) override;
};

/** Fills a rounded control background the way all shell controls do. */
void drawControlBackground (juce::Graphics&, juce::Rectangle<float>, bool hover, bool down, bool on = false);
/** Component ID of the root editor; keyboard shortcuts are handled there. */
inline const char* const editorComponentId = "vm.editor";
/** Gives the keyboard focus back to the root editor (after typing in a field), so shortcuts work again. */
void returnFocusToEditor (juce::Component& from);
/** A 1 px hairline. */
void drawHairline (juce::Graphics&, juce::Rectangle<int> area, bool vertical);
} // namespace vm::ui
