// Small building blocks shared by the inspector and the dialogs: a value field that can be typed and dragged,
// a label / value form layout, section headers, static text lines and a colour swatch strip.
#pragma once
#include "UI/AppContext.h"

namespace vm::ui::panels
{
/** Text formatting and parsing helpers for value fields. */
namespace text
{
    juce::String number (double value, int decimals);
    juce::String withUnit (double value, int decimals, const juce::String& unit);
    /** "+12.0" for positive values, "0.0" for zero. */
    juce::String signedNumber (double value, int decimals);
    /** Reads the first number in a text ("-3,5 dB" -> -3.5). */
    bool parseNumber (const juce::String&, double& value);
    /** "A4", "bb3", "C#5", "F♯2", or a MIDI note number. Without an octave the one nearest to nearMidi is used. */
    bool parseNoteName (const juce::String&, int nearMidi, int& midiNote);
    /** "1:02.345", "62.345", "62,3 s". */
    bool parseSeconds (const juce::String&, double& seconds);
    /** Middle-ellipsis: keeps the start and the end of a long text. */
    juce::String fitMiddle (const juce::String&, const juce::Font&, int width);
}

/**
    A value that can be typed (click) and dragged (vertically or horizontally), with a "mixed" state for
    selections whose members differ and a "none" state when there is nothing to show.
    The field holds no model state: the owner sets what is shown and reacts to the callbacks.
*/
class ValueField : public juce::Component, public juce::SettableTooltipClient
{
public:
    ValueField();
    ~ValueField() override;

    // ---- configuration ----
    std::function<juce::String (double)> format;                  // value -> shown text
    std::function<bool (const juce::String&, double&)> parse;     // typed text -> value (default: a number)
    double unitsPerPixel = 1.0;                                    // drag sensitivity; Shift = a tenth
    bool draggable = true;
    bool editable = true;
    juce::Justification justification = juce::Justification::centredRight;

    // ---- callbacks ----
    std::function<void (double)> onCommit;                 // a value was typed
    std::function<void (const juce::String&)> onCommitText; // text mode: used instead of parse / onCommit
    std::function<void()> onDragBegin;
    std::function<void (double)> onDrag;                   // total change since the drag began, in value units
    std::function<void()> onDragEnd;
    std::function<void()> onReset;                         // Alt-click (or Ctrl / Cmd-click)

    // ---- what is shown ----
    void setValue (double);
    void setText (const juce::String&); // text mode, or a custom rendering of a value
    void setMixed();
    void setNone();
    bool hasValue() const { return state == State::Value; }
    double value() const { return current; }
    bool isBeingEdited() const;
    bool isBeingDragged() const { return dragging; }
    /** Opens the text editor (as a click does). */
    void beginTextEdit();

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseEnter (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override; // Return starts typing
    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override;
    void enablementChanged() override { repaint(); }

private:
    enum class State { Value, Mixed, None };
    void finishTextEdit (bool commit);

    State state = State::None;
    double current = 0.0;
    juce::String shown;
    bool hover = false, dragging = false, pressed = false, finishing = false;
    std::unique_ptr<juce::TextEditor> editor;
};

/** One line of static text (file name, counts, state), optionally in an accent colour. */
class TextLine : public juce::Component, public juce::SettableTooltipClient
{
public:
    void setText (const juce::String& t, juce::Colour c = theme::text);
    const juce::String& text() const { return shown; }
    juce::Justification justification = juce::Justification::centredLeft;
    bool middleEllipsis = false;
    float fontSize = 12.5f;
    void paint (juce::Graphics&) override;

private:
    juce::String shown;
    juce::Colour colour = theme::text;
};

/** The track colours of the theme as clickable swatches. */
class ColourStrip : public juce::Component
{
public:
    std::function<void (juce::Colour)> onPick;
    void setCurrent (juce::Colour c);
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void enablementChanged() override { repaint(); }

private:
    juce::Rectangle<float> swatchBounds (int index) const;
    juce::Colour current;
};

/** Clickable title of a collapsible section. */
class SectionHeader : public juce::Component
{
public:
    explicit SectionHeader (juce::String title);
    std::function<void()> onToggle;
    void setOpen (bool o) { open = o; repaint(); }
    bool isOpen() const { return open; }
    void setSummary (const juce::String& s);
    static constexpr int height = 28;
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hover = false; repaint(); }

private:
    juce::String title, summary;
    bool open = true, hover = false;
};

/**
    A vertical list of rows with a label column and a value column, so that labels and values line up across
    a panel. The form does not own the components it lays out; it adds them as children.
*/
class Form : public juce::Component
{
public:
    int labelWidth = 86;
    int rowHeight = theme::controlHeight;
    int rowGap = 5;
    int padX = 12, padY = 8;

    /** A labelled row; the components share the value column according to their weights (default: equal). */
    void addRow (const juce::String& label, std::vector<juce::Component*> components, std::vector<float> weights = {}, int height = 0);
    /** A row spanning both columns. */
    void addWide (juce::Component* component, int height = 0);
    /** Extra vertical space between two rows. */
    void addSpace (int height);
    void setRowVisible (juce::Component* firstComponentOfRow, bool visible);
    int preferredHeight() const;

    void paint (juce::Graphics&) override;
    void resized() override;
    void enablementChanged() override { repaint(); }

private:
    struct Row
    {
        juce::String label;
        std::vector<juce::Component*> components;
        std::vector<float> weights;
        int height = 0;
        bool wide = false, visible = true;
        int y = 0;
    };
    std::vector<Row> rows;
};

/** A text button that reads as the primary action of a dialog. */
void stylePrimary (juce::TextButton&);
/** Rounded field background used by the custom controls. */
void paintFieldBackground (juce::Graphics&, juce::Rectangle<float>, bool hover, bool active, bool enabled);
} // namespace vm::ui::panels
