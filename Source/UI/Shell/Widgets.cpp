#include "Widgets.h"
#include "VmLookAndFeel.h"

namespace vm::ui
{
void drawControlBackground (juce::Graphics& g, juce::Rectangle<float> r, bool hover, bool down, bool on)
{
    g.setColour (down ? theme::controlActive : (hover ? theme::controlHover : (on ? theme::controlActive : theme::control)));
    g.fillRoundedRectangle (r, theme::corner);
}

void drawHairline (juce::Graphics& g, juce::Rectangle<int> area, bool vertical)
{
    g.setColour (theme::outline);
    if (vertical) g.fillRect (area.getX(), area.getY(), 1, area.getHeight());
    else g.fillRect (area.getX(), area.getY(), area.getWidth(), 1);
}

void returnFocusToEditor (juce::Component& from)
{
    for (auto* c = from.getParentComponent(); c != nullptr; c = c->getParentComponent())
        if (c->getComponentID() == editorComponentId)
        {
            c->grabKeyboardFocus();
            return;
        }
}

// ---- IconButton ------------------------------------------------------------------------------------

IconButton::IconButton (Icon i, const juce::String& text) : juce::Button (text), icon (i), label (text)
{
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);
}

void IconButton::setIcon (Icon i)
{
    if (icon == i) return;
    icon = i;
    repaint();
}

void IconButton::setText (const juce::String& t)
{
    if (label == t) return;
    label = t;
    repaint();
}

int IconButton::idealWidth (int height) const
{
    int w = 0;
    if (icon != Icon::None) w += height;
    if (label.isNotEmpty()) w += int (std::ceil (VmLookAndFeel::textWidth (theme::font (12.5f), label))) + (icon != Icon::None ? 8 : 20);
    return juce::jmax (height, w);
}

void IconButton::bind (Commands& commands, Command c)
{
    boundCommands = &commands;
    boundCommand = c;
    setTooltip (commandTooltip (c));
    onClick = [this] { boundCommands->perform (boundCommand); };
    refresh();
}

void IconButton::refresh()
{
    if (boundCommands == nullptr) return;
    setEnabled (boundCommands->isEnabled (boundCommand));
    setToggleState (boundCommands->isTicked (boundCommand), juce::dontSendNotification);
}

void IconButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto r = getLocalBounds().toFloat().reduced (1.0f);
    const bool on = getToggleState();
    const bool enabled = isEnabled();

    if (primary && enabled)
    {
        g.setColour (down ? theme::accentDeep.darker (0.15f) : (highlighted ? theme::accentDeep.brighter (0.12f) : theme::accentDeep));
        g.fillRoundedRectangle (r, theme::corner);
    }
    else if (enabled && (down || highlighted || on || filled))
    {
        if (on && ! down) g.setColour (onColour.withAlpha (highlighted ? 0.22f : 0.13f));
        else g.setColour (down ? theme::controlActive : (highlighted ? theme::controlHover : theme::control));
        g.fillRoundedRectangle (r, theme::corner);
    }
    else if (filled)
    {
        g.setColour (theme::control.withAlpha (0.5f));
        g.fillRoundedRectangle (r, theme::corner);
    }

    auto colour = primary ? theme::text : (on ? onColour : (highlighted || filled ? theme::text : theme::textDim));
    if (! enabled) colour = theme::textFaint.withAlpha (0.6f);

    auto content = r;
    if (icon != Icon::None)
    {
        const auto iconArea = label.isEmpty() ? content : content.removeFromLeft (content.getHeight());
        drawIcon (g, icon, iconArea.withSizeKeepingCentre (iconSize, iconSize), colour);
    }
    if (label.isNotEmpty())
    {
        g.setColour (colour);
        g.setFont (theme::font (12.5f));
        if (icon != Icon::None) g.drawText (label, content.withTrimmedRight (8.0f), juce::Justification::centredLeft, false);
        else g.drawText (label, content, juce::Justification::centred, false);
    }
}

// ---- DropButton ------------------------------------------------------------------------------------

DropButton::DropButton (Icon i) : juce::Button ({}), icon (i)
{
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);
}

void DropButton::setText (const juce::String& t)
{
    if (text == t) return;
    text = t;
    repaint();
}

void DropButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    drawControlBackground (g, r, highlighted, down);
    const auto colour = dimmed ? theme::textDim : theme::text;
    if (icon != Icon::None) drawIcon (g, icon, r.removeFromLeft (r.getHeight()).withSizeKeepingCentre (15.0f, 15.0f).translated (2.0f, 0.0f), theme::textDim);
    else r.removeFromLeft (8.0f);
    drawIcon (g, Icon::ChevronDown, r.removeFromRight (16.0f).withSizeKeepingCentre (11.0f, 11.0f).translated (-2.0f, 0.0f), theme::textDim, 2.2f);
    g.setColour (colour);
    g.setFont (theme::font (12.5f));
    g.drawText (text, r.withTrimmedLeft (2.0f), juce::Justification::centredLeft, true);
}

// ---- ValueField ------------------------------------------------------------------------------------

ValueField::ValueField()
{
    setWantsKeyboardFocus (false);
    setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
}

void ValueField::setCaption (const juce::String& c)
{
    if (caption == c) return;
    caption = c;
    repaint();
}

void ValueField::setValueText (const juce::String& t, bool isMixed)
{
    if (valueText == t && mixed == isMixed) return;
    valueText = t;
    mixed = isMixed;
    repaint();
}

void ValueField::setActive (bool a)
{
    if (active == a) return;
    active = a;
    if (! active) endTyping (false);
    setMouseCursor (active ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
    repaint();
}

void ValueField::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (theme::window);
    g.fillRoundedRectangle (r, theme::corner);
    if (active && (isMouseOver() || dragging))
    {
        g.setColour (dragging ? theme::accent.withAlpha (0.8f) : theme::controlActive);
        g.drawRoundedRectangle (r.reduced (0.5f), theme::corner, 1.0f);
    }
    if (editor != nullptr) return;

    auto content = r.reduced (7.0f, 0.0f);
    if (caption.isNotEmpty())
    {
        const auto font = theme::font (10.5f);
        g.setFont (font);
        g.setColour (theme::textFaint);
        const float w = VmLookAndFeel::textWidth (font, caption) + 6.0f;
        if (content.getWidth() > w + 34.0f) g.drawText (caption, content.removeFromLeft (w), juce::Justification::centredLeft, false);
    }
    g.setFont (theme::font (12.5f));
    g.setColour (! active ? theme::textFaint : (mixed ? theme::text.withAlpha (0.72f) : theme::text));
    g.drawText (active ? valueText : juce::String::fromUTF8 ("\xe2\x80\x93"), content, juce::Justification::centredRight, true);
}

void ValueField::resized()
{
    if (editor != nullptr) editor->setBounds (getLocalBounds().reduced (1));
}

void ValueField::mouseDown (const juce::MouseEvent& e)
{
    if (! active || editor != nullptr) return;
    dragSteps = 0.0;
    lastDragY = e.getPosition().y;
}

void ValueField::mouseDrag (const juce::MouseEvent& e)
{
    if (! active || editor != nullptr) return;
    if (! dragging)
    {
        if (e.getDistanceFromDragStart() < 3) return;
        dragging = true;
        lastDragY = e.getPosition().y;
        if (onDragStart) onDragStart();
        repaint();
    }
    const int y = e.getPosition().y;
    dragSteps += double (lastDragY - y) * (e.mods.isShiftDown() ? 0.1 : 1.0);
    lastDragY = y;
    if (onDrag) onDrag (dragSteps);
}

void ValueField::mouseUp (const juce::MouseEvent& e)
{
    if (! active) return;
    if (dragging)
    {
        dragging = false;
        if (onDragEnd) onDragEnd();
        repaint();
    }
    else if (editor == nullptr && e.mouseWasClicked() && ! e.mods.isPopupMenu() && onTextEntered)
        beginTyping();
}

void ValueField::mouseDoubleClick (const juce::MouseEvent&)
{
    if (active && onDoubleClick) onDoubleClick();
}

void ValueField::beginTyping()
{
    editor = std::make_unique<juce::TextEditor>();
    editor->setFont (theme::font (12.5f));
    editor->setJustification (juce::Justification::centredRight);
    editor->setIndents (6, 0);
    editor->setColour (juce::TextEditor::outlineColourId, theme::accent);
    editor->setText (textForEditing ? textForEditing() : valueText, false);
    editor->setSelectAllWhenFocused (true);
    editor->onReturnKey = [this] { endTyping (true, true); };
    editor->onEscapeKey = [this] { endTyping (false, true); };
    editor->onFocusLost = [this] { endTyping (true); };
    addAndMakeVisible (*editor);
    resized();
    editor->grabKeyboardFocus();
    repaint();
}

void ValueField::endTyping (bool commit, bool refocus)
{
    if (editor == nullptr) return;
    // take the editor out first: the callbacks below may re-enter through focus changes
    auto ed = std::move (editor);
    const auto text = ed->getText().trim();
    ed->onFocusLost = nullptr;
    removeChildComponent (ed.get());
    juce::MessageManager::callAsync ([e = std::shared_ptr<juce::TextEditor> (std::move (ed))] {});
    repaint();
    if (commit && text.isNotEmpty() && onTextEntered) onTextEntered (text);
    if (refocus) returnFocusToEditor (*this);
}

// ---- Splitter --------------------------------------------------------------------------------------

Splitter::Splitter()
{
    setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
    setRepaintsOnMouseActivity (true);
}

void Splitter::paint (juce::Graphics& g)
{
    const bool hot = isMouseOverOrDragging();
    g.setColour (isMouseButtonDown() ? theme::accentDeep : (hot ? theme::controlActive : theme::outline));
    const int w = hot ? 3 : 1;
    g.fillRect ((getWidth() - w) / 2, 0, w, getHeight());
}

void Splitter::mouseDown (const juce::MouseEvent&)
{
    if (onDragStart) onDragStart();
    repaint();
}

void Splitter::mouseDrag (const juce::MouseEvent& e)
{
    if (onDrag) onDrag (e.getDistanceFromDragStartX());
}

void Splitter::mouseDoubleClick (const juce::MouseEvent&)
{
    if (onDoubleClick) onDoubleClick();
}
} // namespace vm::ui
