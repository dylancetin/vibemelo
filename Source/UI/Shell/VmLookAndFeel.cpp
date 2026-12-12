#include "VmLookAndFeel.h"
#include <juce_gui_extra/juce_gui_extra.h>

namespace vm::ui
{
using juce::Colour;
using juce::Graphics;
using juce::Rectangle;

VmLookAndFeel::VmLookAndFeel()
{
    setColourScheme ({ theme::window, theme::panel, theme::popup, theme::outline, theme::text, theme::control, theme::text, theme::accentDeep,
                       theme::text });
    applyColours();
}

float VmLookAndFeel::textWidth (const juce::Font& f, const juce::String& s) { return juce::GlyphArrangement::getStringWidth (f, s); }

void VmLookAndFeel::applyColours()
{
    using namespace juce;
    const auto none = Colours::transparentBlack;

    setColour (ResizableWindow::backgroundColourId, theme::window);
    setColour (DocumentWindow::textColourId, theme::text);

    setColour (TextButton::buttonColourId, theme::control);
    setColour (TextButton::buttonOnColourId, theme::accentDeep);
    setColour (TextButton::textColourOffId, theme::text);
    setColour (TextButton::textColourOnId, theme::text);
    setColour (ToggleButton::textColourId, theme::text);
    setColour (ToggleButton::tickColourId, theme::accent);
    setColour (ToggleButton::tickDisabledColourId, theme::textFaint);
    setColour (HyperlinkButton::textColourId, theme::accent);

    setColour (Label::textColourId, theme::text);
    setColour (Label::backgroundColourId, none);
    setColour (Label::outlineColourId, none);
    setColour (Label::textWhenEditingColourId, theme::text);
    setColour (Label::backgroundWhenEditingColourId, theme::window);
    setColour (Label::outlineWhenEditingColourId, theme::accent);

    setColour (TextEditor::backgroundColourId, theme::window);
    setColour (TextEditor::textColourId, theme::text);
    setColour (TextEditor::highlightColourId, theme::accentDeep.withAlpha (0.55f));
    setColour (TextEditor::highlightedTextColourId, theme::text);
    setColour (TextEditor::outlineColourId, theme::outline);
    setColour (TextEditor::focusedOutlineColourId, theme::accent);
    setColour (TextEditor::shadowColourId, none);
    setColour (CaretComponent::caretColourId, theme::accent);

    setColour (ComboBox::backgroundColourId, theme::control);
    setColour (ComboBox::textColourId, theme::text);
    setColour (ComboBox::outlineColourId, none);
    setColour (ComboBox::buttonColourId, theme::control);
    setColour (ComboBox::arrowColourId, theme::textDim);
    setColour (ComboBox::focusedOutlineColourId, theme::accent);

    setColour (PopupMenu::backgroundColourId, theme::popup);
    setColour (PopupMenu::textColourId, theme::text);
    setColour (PopupMenu::headerTextColourId, theme::textFaint);
    setColour (PopupMenu::highlightedBackgroundColourId, theme::controlActive);
    setColour (PopupMenu::highlightedTextColourId, theme::text);

    setColour (Slider::backgroundColourId, theme::control);
    setColour (Slider::trackColourId, theme::accentDeep);
    setColour (Slider::thumbColourId, theme::text);
    setColour (Slider::rotarySliderFillColourId, theme::accent);
    setColour (Slider::rotarySliderOutlineColourId, theme::control);
    setColour (Slider::textBoxTextColourId, theme::text);
    setColour (Slider::textBoxBackgroundColourId, theme::window);
    setColour (Slider::textBoxOutlineColourId, theme::outline);
    setColour (Slider::textBoxHighlightColourId, theme::accentDeep.withAlpha (0.55f));

    setColour (ScrollBar::thumbColourId, theme::controlActive);
    setColour (ScrollBar::trackColourId, none);
    setColour (ScrollBar::backgroundColourId, none);

    setColour (TooltipWindow::backgroundColourId, theme::popup);
    setColour (TooltipWindow::textColourId, theme::text);
    setColour (TooltipWindow::outlineColourId, theme::outline);

    setColour (AlertWindow::backgroundColourId, theme::popup);
    setColour (AlertWindow::textColourId, theme::text);
    setColour (AlertWindow::outlineColourId, theme::outline);

    setColour (ListBox::backgroundColourId, theme::window);
    setColour (ListBox::outlineColourId, theme::outline);
    setColour (ListBox::textColourId, theme::text);
    setColour (TableHeaderComponent::backgroundColourId, theme::panelRaised);
    setColour (TableHeaderComponent::textColourId, theme::textDim);
    setColour (TableHeaderComponent::outlineColourId, theme::outline);
    setColour (TableHeaderComponent::highlightColourId, theme::controlHover);
    setColour (TreeView::backgroundColourId, theme::window);
    setColour (TreeView::linesColourId, theme::outline);
    setColour (TreeView::selectedItemBackgroundColourId, theme::controlActive);

    setColour (GroupComponent::outlineColourId, theme::outline);
    setColour (GroupComponent::textColourId, theme::textDim);
    setColour (ProgressBar::backgroundColourId, theme::control);
    setColour (ProgressBar::foregroundColourId, theme::accent);

    setColour (TabbedComponent::backgroundColourId, none);
    setColour (TabbedComponent::outlineColourId, none);
    setColour (TabbedButtonBar::tabOutlineColourId, none);
    setColour (TabbedButtonBar::frontOutlineColourId, none);
    setColour (TabbedButtonBar::tabTextColourId, theme::textDim);
    setColour (TabbedButtonBar::frontTextColourId, theme::text);

    setColour (FileBrowserComponent::currentPathBoxBackgroundColourId, theme::control);
    setColour (FileBrowserComponent::currentPathBoxTextColourId, theme::text);
    setColour (FileBrowserComponent::currentPathBoxArrowColourId, theme::textDim);
    setColour (FileBrowserComponent::filenameBoxBackgroundColourId, theme::window);
    setColour (FileBrowserComponent::filenameBoxTextColourId, theme::text);
    setColour (FileChooserDialogBox::titleTextColourId, theme::text);
    setColour (DirectoryContentsDisplayComponent::textColourId, theme::text);
    setColour (DirectoryContentsDisplayComponent::highlightColourId, theme::controlActive);
    setColour (DirectoryContentsDisplayComponent::highlightedTextColourId, theme::text);
    setColour (FileSearchPathListComponent::backgroundColourId, theme::window);

    setColour (PropertyComponent::backgroundColourId, theme::panelRaised);
    setColour (PropertyComponent::labelTextColourId, theme::textDim);
    setColour (BubbleComponent::backgroundColourId, theme::popup);
    setColour (BubbleComponent::outlineColourId, theme::outline);
    setColour (KeyMappingEditorComponent::backgroundColourId, theme::window);
    setColour (KeyMappingEditorComponent::textColourId, theme::text);
    setColour (ColourSelector::backgroundColourId, theme::popup);
    setColour (ColourSelector::labelTextColourId, theme::text);
}

// ---- buttons ---------------------------------------------------------------------------------------

void VmLookAndFeel::drawButtonBackground (Graphics& g, juce::Button& b, const Colour& background, bool highlighted, bool down)
{
    const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    auto fill = background;
    if (! b.isEnabled()) fill = fill.withMultipliedAlpha (0.45f);
    else if (down) fill = fill.brighter (0.16f);
    else if (highlighted) fill = fill.brighter (0.08f);

    // segmented groups: only the outer corners are rounded
    const bool l = b.isConnectedOnLeft(), rt = b.isConnectedOnRight(), t = b.isConnectedOnTop(), bt = b.isConnectedOnBottom();
    juce::Path p;
    p.addRoundedRectangle (r.getX(), r.getY(), r.getWidth(), r.getHeight(), theme::corner, theme::corner, ! (l || t), ! (rt || t), ! (l || bt),
                           ! (rt || bt));
    g.setColour (fill);
    g.fillPath (p);

    if (b.hasKeyboardFocus (true) && b.isEnabled())
    {
        g.setColour (theme::accent.withAlpha (0.7f));
        g.strokePath (p, juce::PathStrokeType (1.0f));
    }
}

juce::Font VmLookAndFeel::getTextButtonFont (juce::TextButton&, int buttonHeight)
{
    return theme::font (juce::jlimit (11.0f, 13.0f, float (buttonHeight) * 0.55f));
}

void VmLookAndFeel::drawButtonText (Graphics& g, juce::TextButton& b, bool, bool)
{
    g.setFont (getTextButtonFont (b, b.getHeight()));
    auto colour = b.findColour (b.getToggleState() ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId);
    g.setColour (colour.withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.4f));
    g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (8, 0), juce::Justification::centred, 1, 0.9f);
}

void VmLookAndFeel::drawTickBox (Graphics& g, juce::Component& c, float x, float y, float w, float h, bool ticked, bool enabled, bool highlighted,
                                 bool)
{
    const auto box = Rectangle<float> (x, y, w, h).withSizeKeepingCentre (15.0f, 15.0f);
    g.setColour (ticked ? theme::accentDeep : (highlighted ? theme::controlHover : theme::control));
    g.fillRoundedRectangle (box, 3.5f);
    if (! ticked)
    {
        g.setColour (theme::controlActive);
        g.drawRoundedRectangle (box.reduced (0.5f), 3.5f, 1.0f);
    }
    else
    {
        juce::Path tick;
        tick.startNewSubPath (box.getX() + 3.6f, box.getCentreY() + 0.2f);
        tick.lineTo (box.getX() + 6.4f, box.getBottom() - 4.2f);
        tick.lineTo (box.getRight() - 3.4f, box.getY() + 4.4f);
        g.setColour (theme::text.withAlpha (enabled ? 1.0f : 0.5f));
        g.strokePath (tick, juce::PathStrokeType (1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    juce::ignoreUnused (c);
}

void VmLookAndFeel::drawToggleButton (Graphics& g, juce::ToggleButton& b, bool highlighted, bool down)
{
    const float boxSize = 15.0f;
    drawTickBox (g, b, 2.0f, (float (b.getHeight()) - boxSize) * 0.5f, boxSize, boxSize, b.getToggleState(), b.isEnabled(), highlighted, down);
    g.setColour (b.findColour (juce::ToggleButton::textColourId).withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.4f));
    g.setFont (theme::font (13.0f));
    g.drawFittedText (b.getButtonText(), b.getLocalBounds().withTrimmedLeft (int (boxSize) + 9).withTrimmedRight (2),
                      juce::Justification::centredLeft, 2);
}

// ---- sliders ---------------------------------------------------------------------------------------

void VmLookAndFeel::drawLinearSlider (Graphics& g, int x, int y, int width, int height, float sliderPos, float minSliderPos, float maxSliderPos,
                                      juce::Slider::SliderStyle style, juce::Slider& s)
{
    const bool enabled = s.isEnabled();
    const auto track = s.findColour (juce::Slider::backgroundColourId);
    const auto fill = s.findColour (juce::Slider::trackColourId).withMultipliedAlpha (enabled ? 1.0f : 0.4f);
    const auto thumb = s.findColour (juce::Slider::thumbColourId).withMultipliedAlpha (enabled ? 1.0f : 0.4f);

    if (s.isBar())
    {
        const auto r = Rectangle<float> (float (x), float (y), float (width), float (height));
        g.setColour (track);
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (fill);
        g.fillRoundedRectangle (s.isHorizontal() ? r.withRight (sliderPos) : r.withTop (sliderPos), 3.0f);
        return;
    }

    const bool horizontal = s.isHorizontal();
    const float thickness = 4.0f;
    const auto bounds = Rectangle<float> (float (x), float (y), float (width), float (height));
    const auto line = horizontal ? bounds.withSizeKeepingCentre (bounds.getWidth(), thickness) : bounds.withSizeKeepingCentre (thickness, bounds.getHeight());
    g.setColour (track);
    g.fillRoundedRectangle (line, thickness * 0.5f);

    const bool twoValue = style == juce::Slider::TwoValueHorizontal || style == juce::Slider::TwoValueVertical
                          || style == juce::Slider::ThreeValueHorizontal || style == juce::Slider::ThreeValueVertical;
    g.setColour (fill);
    if (twoValue)
        g.fillRoundedRectangle (horizontal ? line.withLeft (minSliderPos).withRight (maxSliderPos) : line.withTop (maxSliderPos).withBottom (minSliderPos),
                                thickness * 0.5f);
    else
    {
        // fill from the slider's "zero": the left / bottom end, or the value 0 for bipolar ranges
        float origin = horizontal ? line.getX() : line.getBottom();
        if (s.getMinimum() < 0.0 && s.getMaximum() > 0.0)
            origin = horizontal ? line.getX() + float (s.valueToProportionOfLength (0.0)) * line.getWidth()
                                : line.getBottom() - float (s.valueToProportionOfLength (0.0)) * line.getHeight();
        if (horizontal) g.fillRoundedRectangle (line.withLeft (juce::jmin (origin, sliderPos)).withRight (juce::jmax (origin, sliderPos)), thickness * 0.5f);
        else g.fillRoundedRectangle (line.withTop (juce::jmin (origin, sliderPos)).withBottom (juce::jmax (origin, sliderPos)), thickness * 0.5f);
    }

    const auto drawThumb = [&] (float pos)
    {
        const auto centre = horizontal ? juce::Point<float> (pos, bounds.getCentreY()) : juce::Point<float> (bounds.getCentreX(), pos);
        const float radius = s.isMouseOverOrDragging() ? 6.0f : 5.0f;
        g.setColour (theme::window.withAlpha (0.6f));
        g.fillEllipse (Rectangle<float> (radius * 2.0f + 3.0f, radius * 2.0f + 3.0f).withCentre (centre));
        g.setColour (thumb);
        g.fillEllipse (Rectangle<float> (radius * 2.0f, radius * 2.0f).withCentre (centre));
    };
    if (twoValue)
    {
        drawThumb (minSliderPos);
        drawThumb (maxSliderPos);
    }
    if (! twoValue || style == juce::Slider::ThreeValueHorizontal || style == juce::Slider::ThreeValueVertical) drawThumb (sliderPos);
}

void VmLookAndFeel::drawRotarySlider (Graphics& g, int x, int y, int width, int height, float pos, float startAngle, float endAngle,
                                      juce::Slider& s)
{
    const auto bounds = Rectangle<float> (float (x), float (y), float (width), float (height)).reduced (3.0f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const float thickness = juce::jlimit (2.5f, 4.0f, radius * 0.22f);
    const float arcRadius = radius - thickness * 0.5f;
    const float angle = startAngle + pos * (endAngle - startAngle);
    const auto centre = bounds.getCentre();
    const float alpha = s.isEnabled() ? 1.0f : 0.4f;

    juce::Path background;
    background.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
    g.setColour (s.findColour (juce::Slider::rotarySliderOutlineColourId));
    g.strokePath (background, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // bipolar ranges fill from the centre position
    float from = startAngle;
    if (s.getMinimum() < 0.0 && s.getMaximum() > 0.0) from = startAngle + float (s.valueToProportionOfLength (0.0)) * (endAngle - startAngle);
    juce::Path value;
    value.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, juce::jmin (from, angle), juce::jmax (from, angle), true);
    g.setColour (s.findColour (juce::Slider::rotarySliderFillColourId).withMultipliedAlpha (alpha));
    g.strokePath (value, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const float knob = arcRadius - thickness - 1.5f;
    if (knob > 3.0f)
    {
        g.setColour (s.isMouseOverOrDragging() ? theme::controlHover : theme::control);
        g.fillEllipse (Rectangle<float> (knob * 2.0f, knob * 2.0f).withCentre (centre));
        juce::Path pointer;
        pointer.addRoundedRectangle (-1.0f, -knob + 2.0f, 2.0f, knob * 0.55f, 1.0f);
        g.setColour (theme::text.withMultipliedAlpha (alpha));
        g.fillPath (pointer, juce::AffineTransform::rotation (angle).translated (centre));
    }
}

juce::Label* VmLookAndFeel::createSliderTextBox (juce::Slider& s)
{
    auto* l = LookAndFeel_V4::createSliderTextBox (s);
    l->setFont (theme::font (12.0f));
    l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::backgroundColourId, theme::control);
    return l;
}

// ---- combo boxes -----------------------------------------------------------------------------------

void VmLookAndFeel::drawComboBox (Graphics& g, int width, int height, bool down, int, int, int, int, juce::ComboBox& box)
{
    const auto r = Rectangle<float> (0.0f, 0.0f, float (width), float (height)).reduced (0.5f);
    auto fill = box.findColour (juce::ComboBox::backgroundColourId);
    if (down || box.isPopupActive()) fill = theme::controlActive;
    else if (box.isMouseOver (true)) fill = theme::controlHover;
    g.setColour (fill.withMultipliedAlpha (box.isEnabled() ? 1.0f : 0.5f));
    g.fillRoundedRectangle (r, theme::corner);
    if (box.hasKeyboardFocus (true))
    {
        g.setColour (theme::accent.withAlpha (0.7f));
        g.drawRoundedRectangle (r, theme::corner, 1.0f);
    }

    juce::Path arrow;
    const float cx = float (width) - 12.0f, cy = float (height) * 0.5f;
    arrow.startNewSubPath (cx - 3.5f, cy - 1.8f);
    arrow.lineTo (cx, cy + 1.8f);
    arrow.lineTo (cx + 3.5f, cy - 1.8f);
    g.setColour (box.findColour (juce::ComboBox::arrowColourId).withMultipliedAlpha (box.isEnabled() ? 1.0f : 0.4f));
    g.strokePath (arrow, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void VmLookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (6, 1, box.getWidth() - 26, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
}

// ---- text ------------------------------------------------------------------------------------------

void VmLookAndFeel::fillTextEditorBackground (Graphics& g, int width, int height, juce::TextEditor& e)
{
    g.setColour (e.findColour (juce::TextEditor::backgroundColourId));
    g.fillRoundedRectangle (0.0f, 0.0f, float (width), float (height), 4.0f);
}

void VmLookAndFeel::drawTextEditorOutline (Graphics& g, int width, int height, juce::TextEditor& e)
{
    if (! e.isEnabled()) return;
    const bool focused = e.hasKeyboardFocus (true) && ! e.isReadOnly();
    const auto colour = e.findColour (focused ? juce::TextEditor::focusedOutlineColourId : juce::TextEditor::outlineColourId);
    if (colour.isTransparent()) return;
    g.setColour (colour);
    g.drawRoundedRectangle (Rectangle<float> (0.0f, 0.0f, float (width), float (height)).reduced (0.5f), 4.0f, 1.0f);
}

juce::Font VmLookAndFeel::getLabelFont (juce::Label& l) { return l.getFont(); }
juce::BorderSize<int> VmLookAndFeel::getLabelBorderSize (juce::Label& l) { return l.getBorderSize(); }

// ---- popup menus -----------------------------------------------------------------------------------

void VmLookAndFeel::drawPopupMenuBackground (Graphics& g, int width, int height)
{
    const auto r = Rectangle<float> (0.0f, 0.0f, float (width), float (height));
    g.fillAll (theme::popup);
    g.setColour (theme::controlActive);
    g.drawRect (r, 1.0f);
}

void VmLookAndFeel::getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int standardMenuItemHeight, int& idealWidth,
                                               int& idealHeight)
{
    if (isSeparator)
    {
        idealWidth = 50;
        idealHeight = 9;
        return;
    }
    const auto font = getPopupMenuFont();
    idealHeight = standardMenuItemHeight > 0 ? standardMenuItemHeight : 26;
    idealWidth = int (std::ceil (textWidth (font, text))) + 30 + 34 + 60; // tick column, shortcut column, air
}

void VmLookAndFeel::drawPopupMenuItem (Graphics& g, const Rectangle<int>& area, bool isSeparator, bool isActive, bool isHighlighted, bool isTicked,
                                       bool hasSubMenu, const juce::String& text, const juce::String& shortcutKeyText, const juce::Drawable* icon,
                                       const Colour* textColour)
{
    if (isSeparator)
    {
        g.setColour (theme::outline.brighter (0.12f));
        g.fillRect (area.reduced (10, 0).withSizeKeepingCentre (area.getWidth() - 20, 1));
        return;
    }

    auto r = area.reduced (5, 0);
    if (isHighlighted && isActive)
    {
        g.setColour (theme::controlActive);
        g.fillRoundedRectangle (r.toFloat(), 4.0f);
    }
    const auto colour = (textColour != nullptr ? *textColour : theme::text).withMultipliedAlpha (isActive ? 1.0f : 0.38f);

    auto tickArea = r.removeFromLeft (24).toFloat();
    if (icon != nullptr) icon->drawWithin (g, tickArea.reduced (4.0f), juce::RectanglePlacement::centred, isActive ? 1.0f : 0.4f);
    else if (isTicked)
    {
        juce::Path tick;
        const auto c = tickArea.getCentre();
        tick.startNewSubPath (c.x - 4.0f, c.y);
        tick.lineTo (c.x - 1.2f, c.y + 3.0f);
        tick.lineTo (c.x + 4.2f, c.y - 3.4f);
        g.setColour (theme::accent.withMultipliedAlpha (isActive ? 1.0f : 0.5f));
        g.strokePath (tick, juce::PathStrokeType (1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    r.removeFromRight (4);
    if (hasSubMenu)
    {
        const auto a = r.removeFromRight (14).toFloat();
        juce::Path arrow;
        arrow.startNewSubPath (a.getCentreX() - 1.8f, a.getCentreY() - 3.6f);
        arrow.lineTo (a.getCentreX() + 1.8f, a.getCentreY());
        arrow.lineTo (a.getCentreX() - 1.8f, a.getCentreY() + 3.6f);
        g.setColour (theme::textDim.withMultipliedAlpha (isActive ? 1.0f : 0.4f));
        g.strokePath (arrow, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    const auto font = getPopupMenuFont();
    g.setFont (font);
    if (shortcutKeyText.isNotEmpty())
    {
        g.setColour (theme::textDim.withMultipliedAlpha (isActive ? 1.0f : 0.4f));
        g.setFont (theme::font (12.0f));
        g.drawText (shortcutKeyText, r, juce::Justification::centredRight, false);
        g.setFont (font);
    }
    g.setColour (colour);
    g.drawFittedText (text, r, juce::Justification::centredLeft, 1, 0.95f);
}

void VmLookAndFeel::drawPopupMenuSectionHeader (Graphics& g, const Rectangle<int>& area, const juce::String& sectionName)
{
    g.setFont (theme::font (10.5f, true));
    g.setColour (theme::textFaint);
    g.drawText (sectionName.toUpperCase(), area.withTrimmedLeft (14).withTrimmedTop (3), juce::Justification::centredLeft, true);
}

void VmLookAndFeel::drawMenuBarBackground (Graphics& g, int, int, bool, juce::MenuBarComponent&) { g.fillAll (theme::panel); }

juce::Font VmLookAndFeel::getMenuBarFont (juce::MenuBarComponent&, int, const juce::String&) { return theme::font (13.0f); }

int VmLookAndFeel::getMenuBarItemWidth (juce::MenuBarComponent& bar, int index, const juce::String& text)
{
    return int (std::ceil (textWidth (getMenuBarFont (bar, index, text), text))) + 20;
}

void VmLookAndFeel::drawMenuBarItem (Graphics& g, int width, int height, int index, const juce::String& text, bool isMouseOverItem, bool isMenuOpen,
                                     bool, juce::MenuBarComponent& bar)
{
    const bool active = bar.isEnabled();
    if (active && (isMenuOpen || isMouseOverItem))
    {
        g.setColour (isMenuOpen ? theme::controlActive : theme::control);
        g.fillRoundedRectangle (Rectangle<float> (0.0f, 0.0f, float (width), float (height)).reduced (1.0f, 3.0f), 4.0f);
    }
    g.setColour ((isMenuOpen || isMouseOverItem) ? theme::text : theme::textDim);
    g.setFont (getMenuBarFont (bar, index, text));
    g.drawText (text, 0, 0, width, height, juce::Justification::centred, false);
}

// ---- scrollbars ------------------------------------------------------------------------------------

void VmLookAndFeel::drawScrollbar (Graphics& g, juce::ScrollBar& bar, int x, int y, int width, int height, bool isVertical, int thumbStart,
                                   int thumbSize, bool isMouseOver, bool isMouseDown)
{
    if (thumbSize <= 0) return;
    auto thumb = isVertical ? Rectangle<float> (float (x), float (thumbStart), float (width), float (thumbSize))
                            : Rectangle<float> (float (thumbStart), float (y), float (thumbSize), float (height));
    thumb = thumb.reduced (2.5f);
    auto colour = bar.findColour (juce::ScrollBar::thumbColourId);
    if (isMouseDown) colour = colour.brighter (0.3f);
    else if (isMouseOver) colour = colour.brighter (0.15f);
    g.setColour (colour);
    g.fillRoundedRectangle (thumb, juce::jmin (thumb.getWidth(), thumb.getHeight()) * 0.5f);
}

// ---- tooltips --------------------------------------------------------------------------------------

namespace
{
juce::TextLayout layoutTooltip (const juce::String& text)
{
    juce::AttributedString s;
    s.setJustification (juce::Justification::centredLeft);
    s.append (text, theme::font (12.5f), theme::text);
    juce::TextLayout tl;
    tl.createLayoutWithBalancedLineLengths (s, 340.0f);
    return tl;
}
} // namespace

Rectangle<int> VmLookAndFeel::getTooltipBounds (const juce::String& text, juce::Point<int> screenPos, Rectangle<int> parentArea)
{
    const auto tl = layoutTooltip (text);
    const int w = int (std::ceil (tl.getWidth())) + 18, h = int (std::ceil (tl.getHeight())) + 12;
    return Rectangle<int> (screenPos.x > parentArea.getCentreX() ? screenPos.x - (w + 12) : screenPos.x + 16,
                           screenPos.y > parentArea.getCentreY() ? screenPos.y - (h + 8) : screenPos.y + 20, w, h)
        .constrainedWithin (parentArea);
}

void VmLookAndFeel::drawTooltip (Graphics& g, const juce::String& text, int width, int height)
{
    const auto r = Rectangle<float> (0.0f, 0.0f, float (width), float (height));
    g.setColour (theme::popup);
    g.fillRoundedRectangle (r, 5.0f);
    g.setColour (theme::controlActive);
    g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
    layoutTooltip (text).draw (g, r.reduced (9.0f, 6.0f));
}

// ---- alert, callout, dialog windows -----------------------------------------------------------------

void VmLookAndFeel::drawAlertBox (Graphics& g, juce::AlertWindow& alert, const Rectangle<int>& textArea, juce::TextLayout& textLayout)
{
    const auto bounds = alert.getLocalBounds().toFloat();
    g.setColour (theme::popup);
    g.fillRoundedRectangle (bounds, 8.0f);
    g.setColour (theme::controlActive);
    g.drawRoundedRectangle (bounds.reduced (0.5f), 8.0f, 1.0f);

    // a small coloured mark instead of the stock icons
    auto text = textArea;
    Colour mark = theme::accent;
    switch (alert.getAlertType())
    {
        case juce::MessageBoxIconType::WarningIcon: mark = theme::warn; break;
        case juce::MessageBoxIconType::QuestionIcon: mark = theme::accent; break;
        case juce::MessageBoxIconType::InfoIcon: mark = theme::accent; break;
        case juce::MessageBoxIconType::NoIcon: mark = juce::Colours::transparentBlack; break;
    }
    if (! mark.isTransparent())
    {
        g.setColour (mark);
        g.fillRoundedRectangle (float (text.getX()), float (text.getY()) + 3.0f, 3.0f, juce::jmin (float (text.getHeight()) - 6.0f, 44.0f), 1.5f);
        text.removeFromLeft (14);
    }
    g.setColour (theme::text);
    textLayout.draw (g, text.toFloat());
}

void VmLookAndFeel::drawCallOutBoxBackground (juce::CallOutBox&, Graphics& g, const juce::Path& path, juce::Image&)
{
    g.setColour (theme::popup);
    g.fillPath (path);
    g.setColour (theme::controlActive);
    g.strokePath (path, juce::PathStrokeType (1.0f));
}

void VmLookAndFeel::drawDocumentWindowTitleBar (juce::DocumentWindow& window, Graphics& g, int w, int h, int titleSpaceX, int titleSpaceW,
                                                const juce::Image*, bool)
{
    g.fillAll (theme::panel);
    g.setColour (theme::outline);
    g.fillRect (0, h - 1, w, 1);
    g.setFont (theme::font (13.0f, true));
    g.setColour (window.isActiveWindow() ? theme::text : theme::textDim);
    g.drawText (window.getName(), titleSpaceX, 0, titleSpaceW, h, juce::Justification::centred, true);
}

// ---- misc ------------------------------------------------------------------------------------------

void VmLookAndFeel::drawGroupComponentOutline (Graphics& g, int w, int h, const juce::String& text, const juce::Justification&,
                                               juce::GroupComponent& group)
{
    const float textH = 14.0f;
    g.setColour (group.findColour (juce::GroupComponent::outlineColourId));
    g.drawRoundedRectangle (Rectangle<float> (0.5f, textH * 0.5f, float (w) - 1.0f, float (h) - textH * 0.5f - 0.5f), theme::corner, 1.0f);
    if (text.isNotEmpty())
    {
        const auto font = theme::font (11.0f, true);
        const int tw = int (std::ceil (textWidth (font, text.toUpperCase()))) + 10;
        g.setColour (group.findParentComponentOfClass<juce::ResizableWindow>() != nullptr ? theme::window : theme::panel);
        g.fillRect (10, 0, tw, int (textH));
        g.setColour (group.findColour (juce::GroupComponent::textColourId));
        g.setFont (font);
        g.drawText (text.toUpperCase(), 10, 0, tw, int (textH), juce::Justification::centred, false);
    }
}

void VmLookAndFeel::drawProgressBar (Graphics& g, juce::ProgressBar& bar, int width, int height, double progress, const juce::String& textToShow)
{
    const auto r = Rectangle<float> (0.0f, 0.0f, float (width), float (height));
    const float radius = juce::jmin (4.0f, r.getHeight() * 0.5f);
    g.setColour (bar.findColour (juce::ProgressBar::backgroundColourId));
    g.fillRoundedRectangle (r, radius);
    g.setColour (bar.findColour (juce::ProgressBar::foregroundColourId));
    if (progress >= 0.0 && progress <= 1.0) g.fillRoundedRectangle (r.withWidth (juce::jmax (r.getHeight(), r.getWidth() * float (progress))), radius);
    else
    {
        // indeterminate: a block sliding back and forth
        const double phase = std::fmod (juce::Time::getMillisecondCounterHiRes() / 1400.0, 1.0);
        const float w = r.getWidth() * 0.3f;
        const float pos = float (0.5 - 0.5 * std::cos (phase * juce::MathConstants<double>::twoPi)) * (r.getWidth() - w);
        g.fillRoundedRectangle (r.withX (pos).withWidth (w), radius);
    }
    if (textToShow.isNotEmpty() && height >= 14)
    {
        g.setColour (theme::text);
        g.setFont (theme::font (juce::jmin (12.0f, float (height) * 0.7f)));
        g.drawText (textToShow, 0, 0, width, height, juce::Justification::centred, false);
    }
}

int VmLookAndFeel::getTabButtonBestWidth (juce::TabBarButton& b, int)
{
    return int (std::ceil (textWidth (theme::font (12.5f, true), b.getButtonText()))) + 24;
}

void VmLookAndFeel::drawTabButton (juce::TabBarButton& b, Graphics& g, bool isMouseOver, bool)
{
    const auto r = b.getActiveArea().toFloat();
    const bool front = b.isFrontTab();
    g.setColour (front ? theme::text : (isMouseOver ? theme::text.withAlpha (0.8f) : theme::textDim));
    g.setFont (theme::font (12.5f, front));
    g.drawText (b.getButtonText(), r, juce::Justification::centred, false);
    if (front)
    {
        g.setColour (theme::accent);
        const bool vertical = b.getTabbedButtonBar().isVertical();
        if (vertical) g.fillRoundedRectangle (r.getX(), r.getY() + 5.0f, 2.0f, r.getHeight() - 10.0f, 1.0f);
        else g.fillRoundedRectangle (r.getX() + 8.0f, r.getBottom() - 2.0f, r.getWidth() - 16.0f, 2.0f, 1.0f);
    }
}

void VmLookAndFeel::drawTabAreaBehindFrontButton (juce::TabbedButtonBar& bar, Graphics& g, int w, int h)
{
    g.setColour (theme::outline);
    if (bar.isVertical()) g.fillRect (w - 1, 0, 1, h);
    else g.fillRect (0, h - 1, w, 1);
}

void VmLookAndFeel::drawStretchableLayoutResizerBar (Graphics& g, int w, int h, bool, bool isMouseOver, bool isMouseDragging)
{
    g.fillAll (isMouseDragging ? theme::accentDeep : (isMouseOver ? theme::controlActive : theme::outline));
    juce::ignoreUnused (w, h);
}

void VmLookAndFeel::drawFileBrowserRow (Graphics& g, int width, int height, const juce::File&, const juce::String& filename, juce::Image*,
                                        const juce::String& fileSizeDescription, const juce::String& fileTimeDescription, bool isDirectory,
                                        bool isItemSelected, int, juce::DirectoryContentsDisplayComponent&)
{
    if (isItemSelected)
    {
        g.setColour (theme::controlActive);
        g.fillRoundedRectangle (Rectangle<float> (2.0f, 1.0f, float (width) - 4.0f, float (height) - 2.0f), 4.0f);
    }

    // folder / file glyph
    const auto icon = Rectangle<float> (10.0f, 0.0f, 16.0f, float (height)).withSizeKeepingCentre (14.0f, 11.0f);
    if (isDirectory)
    {
        juce::Path folder;
        folder.addRoundedRectangle (icon.getX(), icon.getY() + 2.0f, icon.getWidth(), icon.getHeight() - 2.0f, 2.0f);
        folder.addRoundedRectangle (icon.getX(), icon.getY(), icon.getWidth() * 0.45f, 4.0f, 1.5f);
        g.setColour (theme::accentDeep);
        g.fillPath (folder);
    }
    else
    {
        g.setColour (theme::textFaint);
        g.drawRoundedRectangle (icon.withSizeKeepingCentre (9.0f, 12.0f), 1.5f, 1.2f);
    }

    const int x = 34;
    g.setFont (theme::font (13.0f));
    g.setColour (theme::text);
    if (width > 450 && ! isDirectory)
    {
        const int sizeX = juce::roundToInt (float (width) * 0.7f), dateX = juce::roundToInt (float (width) * 0.8f);
        g.drawFittedText (filename, x, 0, sizeX - x, height, juce::Justification::centredLeft, 1);
        g.setFont (theme::font (12.0f));
        g.setColour (theme::textDim);
        g.drawFittedText (fileSizeDescription, sizeX, 0, dateX - sizeX - 8, height, juce::Justification::centredRight, 1);
        g.drawFittedText (fileTimeDescription, dateX, 0, width - 8 - dateX, height, juce::Justification::centredRight, 1);
    }
    else
        g.drawFittedText (filename, x, 0, width - x, height, juce::Justification::centredLeft, 1);
}
} // namespace vm::ui
