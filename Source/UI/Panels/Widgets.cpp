#include "Widgets.h"

namespace vm::ui::panels
{
namespace text
{
juce::String number (double value, int decimals)
{
    if (std::abs (value) < 0.5 * std::pow (10.0, -decimals)) value = 0.0; // no "-0.0"
    // (juce::String (double, 0) means "as many decimals as it takes", not "none")
    return decimals > 0 ? juce::String (value, decimals) : juce::String (juce::int64 (std::llround (value)));
}

juce::String withUnit (double value, int decimals, const juce::String& unit) { return number (value, decimals) + " " + unit; }

juce::String signedNumber (double value, int decimals)
{
    const auto s = number (value, decimals);
    return (value > 0.0 && s.containsAnyOf ("123456789")) ? "+" + s : s;
}

bool parseNumber (const juce::String& textIn, double& value)
{
    auto t = textIn.trim().replaceCharacter (',', '.').replace (juce::String::fromUTF8 ("\xe2\x88\x92"), "-");
    const int start = t.indexOfAnyOf ("+-.0123456789");
    if (start < 0) return false;
    t = t.substring (start);
    int end = 0;
    bool digits = false;
    while (end < t.length())
    {
        const auto c = t[end];
        const bool sign = (c == '+' || c == '-') && end == 0;
        const bool digit = c >= '0' && c <= '9';
        if (! (sign || digit || c == '.')) break;
        digits = digits || digit;
        ++end;
    }
    if (! digits) return false;
    value = t.substring (0, end).getDoubleValue();
    return std::isfinite (value);
}

bool parseNoteName (const juce::String& textIn, int nearMidi, int& midiNote)
{
    const auto t = textIn.trim();
    if (t.isEmpty()) return false;
    static const int semis[] = { 9, 11, 0, 2, 4, 5, 7 }; // A B C D E F G
    const auto first = juce::CharacterFunctions::toUpperCase (t[0]);
    if (first < 'A' || first > 'G')
    {
        double v = 0.0;
        if (! parseNumber (t, v)) return false;
        midiNote = juce::jlimit (0, 127, juce::roundToInt (v));
        return true;
    }
    int pc = semis[first - 'A'];
    int i = 1;
    for (; i < t.length(); ++i)
    {
        const auto c = t[i];
        if (c == '#' || c == 0x266f) ++pc;
        else if (c == 'b' || c == 0x266d) --pc;
        else if (c != ' ') break;
    }
    const auto rest = t.substring (i).trim();
    if (rest.isNotEmpty())
    {
        if (! rest.containsOnly ("-0123456789")) return false;
        midiNote = (rest.getIntValue() + 1) * 12 + pc;
    }
    else
    {
        const int base = ((pc % 12) + 12) % 12;
        midiNote = base + 12 * juce::roundToInt ((nearMidi - base) / 12.0);
    }
    midiNote = juce::jlimit (0, 127, midiNote);
    return true;
}

bool parseSeconds (const juce::String& textIn, double& seconds)
{
    const auto t = textIn.trim();
    const int colon = t.indexOfChar (':');
    if (colon < 0) return parseNumber (t, seconds);
    double minutes = 0.0, secs = 0.0;
    const auto left = t.substring (0, colon).trim();
    if (! parseNumber (left.isEmpty() ? "0" : left, minutes)) return false;
    if (! parseNumber (t.substring (colon + 1), secs)) secs = 0.0;
    const bool negative = left.startsWithChar ('-');
    seconds = std::abs (minutes) * 60.0 + std::abs (secs);
    if (negative) seconds = -seconds;
    return true;
}

juce::String fitMiddle (const juce::String& s, const juce::Font& font, int width)
{
    if (juce::GlyphArrangement::getStringWidthInt (font, s) <= width) return s;
    const juce::String dots = juce::String::fromUTF8 ("\xe2\x80\xa6");
    for (int keep = s.length() - 1; keep >= 2; --keep)
    {
        const int head = (keep + 1) / 2, tail = keep - head;
        const auto candidate = s.substring (0, head) + dots + s.substring (s.length() - tail);
        if (juce::GlyphArrangement::getStringWidthInt (font, candidate) <= width) return candidate;
    }
    return dots;
}
} // namespace text

void paintFieldBackground (juce::Graphics& g, juce::Rectangle<float> r, bool hover, bool active, bool enabled)
{
    g.setColour (! enabled ? theme::panelRaised : active ? theme::controlActive : hover ? theme::controlHover : theme::control);
    g.fillRoundedRectangle (r, theme::corner - 1.0f);
}

void stylePrimary (juce::TextButton& b)
{
    b.setColour (juce::TextButton::buttonColourId, theme::accentDeep);
    b.setColour (juce::TextButton::textColourOffId, theme::text);
    b.getProperties().set ("vmPrimary", true);
}

// ---- ValueField ------------------------------------------------------------------------------------------

ValueField::ValueField()
{
    setRepaintsOnMouseActivity (false);
    setWantsKeyboardFocus (true); // so that keys pressed after using a field reach the panel it is in
    parse = [] (const juce::String& s, double& v) { return text::parseNumber (s, v); };
    format = [] (double v) { return text::number (v, 2); };
}

ValueField::~ValueField() = default;

void ValueField::setValue (double v)
{
    const auto t = format ? format (v) : juce::String (v);
    if (state == State::Value && juce::exactlyEqual (current, v) && shown == t) return;
    state = State::Value;
    current = v;
    shown = t;
    repaint();
}

void ValueField::setText (const juce::String& t)
{
    if (state == State::Value && shown == t) return;
    state = State::Value;
    shown = t;
    repaint();
}

void ValueField::setMixed()
{
    if (state == State::Mixed) return;
    state = State::Mixed;
    shown = "mixed";
    repaint();
}

void ValueField::setNone()
{
    if (state == State::None) return;
    state = State::None;
    shown = juce::String::fromUTF8 ("\xe2\x80\x93");
    repaint();
}

bool ValueField::isBeingEdited() const { return editor != nullptr && editor->isVisible(); }

void ValueField::paint (juce::Graphics& g)
{
    const bool usable = isEnabled() && state != State::None && (editable || draggable);
    const auto r = getLocalBounds().toFloat();
    if (editable || draggable) paintFieldBackground (g, r, hover && usable, dragging, isEnabled());
    if (isBeingEdited()) return;
    if (hasKeyboardFocus (false) && usable && editable && ! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
    {
        g.setColour (theme::accentDeep);
        g.drawRoundedRectangle (r.reduced (0.5f), theme::corner - 1.0f, 1.0f);
    }
    g.setFont (theme::font (12.5f));
    g.setColour (! isEnabled() || state == State::None ? theme::textFaint : state == State::Mixed ? theme::textDim : theme::text);
    g.drawText (state == State::None ? juce::String::fromUTF8 ("\xe2\x80\x93") : shown, getLocalBounds().reduced (7, 0), justification, true);
}

void ValueField::resized()
{
    if (editor != nullptr) editor->setBounds (getLocalBounds());
}

void ValueField::mouseEnter (const juce::MouseEvent&) { hover = true; repaint(); }
void ValueField::mouseExit (const juce::MouseEvent&) { hover = false; repaint(); }

void ValueField::mouseDown (const juce::MouseEvent& e)
{
    pressed = false;
    if (! isEnabled() || state == State::None || e.mods.isPopupMenu()) return;
    if ((e.mods.isAltDown() || e.mods.isCommandDown()) && onReset)
    {
        onReset();
        return;
    }
    pressed = true;
}

void ValueField::mouseDrag (const juce::MouseEvent& e)
{
    if (! pressed || ! draggable) return;
    if (! dragging)
    {
        if (e.getDistanceFromDragStart() < 3) return;
        dragging = true;
        repaint();
        if (onDragBegin) onDragBegin();
    }
    const double pixels = double (e.getDistanceFromDragStartX()) - double (e.getDistanceFromDragStartY());
    if (onDrag) onDrag (pixels * unitsPerPixel * (e.mods.isShiftDown() ? 0.1 : 1.0));
}

void ValueField::mouseUp (const juce::MouseEvent& e)
{
    if (! pressed) return;
    pressed = false;
    if (dragging)
    {
        dragging = false;
        repaint();
        if (onDragEnd) onDragEnd();
    }
    else if (editable && e.mouseWasClicked() && getLocalBounds().contains (e.getPosition()))
        beginTextEdit();
}

bool ValueField::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::returnKey && editable && isEnabled() && state != State::None && ! isBeingEdited())
    {
        beginTextEdit();
        return true;
    }
    return false;
}

void ValueField::focusGained (FocusChangeType) { repaint(); }
void ValueField::focusLost (FocusChangeType) { repaint(); }

void ValueField::beginTextEdit()
{
    if (! editable || ! isEnabled()) return;
    if (editor == nullptr)
    {
        editor = std::make_unique<juce::TextEditor>();
        editor->setFont (theme::font (12.5f));
        editor->setJustification (justification);
        editor->setIndents (6, 0);
        editor->setColour (juce::TextEditor::backgroundColourId, theme::window);
        editor->setColour (juce::TextEditor::textColourId, theme::text);
        editor->setColour (juce::TextEditor::highlightColourId, theme::accentDeep);
        editor->setColour (juce::TextEditor::highlightedTextColourId, theme::text);
        editor->setColour (juce::TextEditor::outlineColourId, theme::accentDeep);
        editor->setColour (juce::TextEditor::focusedOutlineColourId, theme::accent);
        editor->setColour (juce::CaretComponent::caretColourId, theme::accent);
        editor->setSelectAllWhenFocused (true);
        editor->onReturnKey = [this] { finishTextEdit (true); };
        editor->onEscapeKey = [this] { finishTextEdit (false); };
        editor->onFocusLost = [this] { finishTextEdit (true); };
        addChildComponent (*editor);
    }
    editor->setBounds (getLocalBounds());
    editor->setText (state == State::Value ? shown : juce::String(), false);
    editor->setVisible (true);
    editor->grabKeyboardFocus();
    editor->selectAll();
    repaint();
}

void ValueField::finishTextEdit (bool commit)
{
    if (finishing || editor == nullptr || ! editor->isVisible()) return;
    finishing = true;
    const auto typed = editor->getText().trim();
    const bool changed = typed != (state == State::Value ? shown : juce::String());
    editor->setVisible (false);
    finishing = false;
    repaint();
    if (! commit || ! changed) return;
    if (onCommitText)
    {
        onCommitText (typed);
        return;
    }
    double v = 0.0;
    if (typed.isNotEmpty() && parse && parse (typed, v) && onCommit) onCommit (v);
}

// ---- TextLine --------------------------------------------------------------------------------------------

void TextLine::setText (const juce::String& t, juce::Colour c)
{
    if (shown == t && colour == c) return;
    shown = t;
    colour = c;
    repaint();
}

void TextLine::paint (juce::Graphics& g)
{
    const auto font = theme::font (fontSize);
    g.setFont (font);
    g.setColour (isEnabled() ? colour : theme::textFaint);
    const auto area = getLocalBounds();
    g.drawText (middleEllipsis ? text::fitMiddle (shown, font, area.getWidth()) : shown, area, justification, true);
}

// ---- ColourStrip -----------------------------------------------------------------------------------------

void ColourStrip::setCurrent (juce::Colour c)
{
    if (current == c) return;
    current = c;
    repaint();
}

juce::Rectangle<float> ColourStrip::swatchBounds (int index) const
{
    const int n = int (theme::trackColours.size());
    const float size = juce::jmin (float (getHeight()) - 6.0f, (float (getWidth()) - float (n - 1) * 4.0f) / float (n));
    const float step = (float (getWidth()) - size) / float (n - 1);
    return { float (index) * step, (float (getHeight()) - size) * 0.5f, size, size };
}

void ColourStrip::paint (juce::Graphics& g)
{
    for (int i = 0; i < int (theme::trackColours.size()); ++i)
    {
        const auto c = theme::trackColours[(std::size_t) i];
        const auto r = swatchBounds (i);
        g.setColour (isEnabled() ? c : c.withAlpha (0.25f));
        g.fillEllipse (r.reduced (2.0f));
        if (isEnabled() && c.getARGB() == current.getARGB())
        {
            g.setColour (theme::text);
            g.drawEllipse (r, 1.5f);
        }
    }
}

void ColourStrip::mouseUp (const juce::MouseEvent& e)
{
    if (! isEnabled() || ! e.mouseWasClicked()) return;
    for (int i = 0; i < int (theme::trackColours.size()); ++i)
        if (swatchBounds (i).expanded (2.0f).contains (e.position))
        {
            if (onPick) onPick (theme::trackColours[(std::size_t) i]);
            return;
        }
}

// ---- SectionHeader ---------------------------------------------------------------------------------------

SectionHeader::SectionHeader (juce::String t) : title (std::move (t)) { setMouseCursor (juce::MouseCursor::PointingHandCursor); }

void SectionHeader::setSummary (const juce::String& s)
{
    if (summary == s) return;
    summary = s;
    repaint();
}

void SectionHeader::paint (juce::Graphics& g)
{
    g.fillAll (hover ? theme::control : theme::panelRaised);
    g.setColour (theme::outline);
    g.fillRect (0, getHeight() - 1, getWidth(), 1);

    juce::Path chevron;
    const float cx = 17.0f, cy = float (getHeight()) * 0.5f - 0.5f;
    if (open) chevron.addTriangle (cx - 4.0f, cy - 2.5f, cx + 4.0f, cy - 2.5f, cx, cy + 3.0f);
    else chevron.addTriangle (cx - 2.5f, cy - 4.0f, cx - 2.5f, cy + 4.0f, cx + 3.0f, cy);
    g.setColour (theme::textDim);
    g.fillPath (chevron);

    const auto titleFont = theme::font (12.0f, true);
    g.setFont (titleFont);
    g.setColour (theme::text);
    const auto upper = title.toUpperCase();
    g.drawText (upper, 30, 0, getWidth() - 40, getHeight() - 1, juce::Justification::centredLeft, true);
    if (summary.isNotEmpty())
    {
        const int used = 30 + juce::GlyphArrangement::getStringWidthInt (titleFont, upper) + 10;
        g.setFont (theme::font (11.5f));
        g.setColour (theme::textDim);
        g.drawText (summary, used, 0, getWidth() - used - 12, getHeight() - 1, juce::Justification::centredRight, true);
    }
}

void SectionHeader::mouseUp (const juce::MouseEvent& e)
{
    if (e.mouseWasClicked() && onToggle) onToggle();
}

// ---- Form ------------------------------------------------------------------------------------------------

void Form::addRow (const juce::String& label, std::vector<juce::Component*> components, std::vector<float> weights, int height)
{
    Row r;
    r.label = label;
    r.components = std::move (components);
    r.weights = std::move (weights);
    r.weights.resize (r.components.size(), 1.0f);
    r.height = height > 0 ? height : rowHeight;
    for (auto* c : r.components) addAndMakeVisible (c);
    rows.push_back (std::move (r));
}

void Form::addWide (juce::Component* component, int height)
{
    Row r;
    r.components = { component };
    r.weights = { 1.0f };
    r.height = height > 0 ? height : rowHeight;
    r.wide = true;
    addAndMakeVisible (component);
    rows.push_back (std::move (r));
}

void Form::addSpace (int height)
{
    Row r;
    r.height = height;
    r.wide = true;
    rows.push_back (std::move (r));
}

void Form::setRowVisible (juce::Component* first, bool visible)
{
    for (auto& r : rows)
        if (! r.components.empty() && r.components.front() == first && r.visible != visible)
        {
            r.visible = visible;
            for (auto* c : r.components) c->setVisible (visible);
            resized();
            repaint();
        }
}

int Form::preferredHeight() const
{
    int h = padY * 2;
    bool first = true;
    for (const auto& r : rows)
    {
        if (! r.visible) continue;
        h += r.height + (first ? 0 : rowGap);
        first = false;
    }
    return h;
}

void Form::paint (juce::Graphics& g)
{
    g.setFont (theme::font (12.0f));
    g.setColour (isEnabled() ? theme::textDim : theme::textFaint);
    for (const auto& r : rows)
        if (r.visible && ! r.wide && r.label.isNotEmpty())
            g.drawText (r.label, padX, r.y, labelWidth - 6, r.height, juce::Justification::centredLeft, true);
}

void Form::resized()
{
    int y = padY;
    const int gapX = 5;
    for (auto& r : rows)
    {
        if (! r.visible) continue;
        r.y = y;
        const int left = r.wide ? padX : padX + labelWidth;
        const int width = juce::jmax (0, getWidth() - padX - left);
        float total = 0.0f;
        for (auto w : r.weights) total += w;
        const float usable = float (width - gapX * juce::jmax (0, int (r.components.size()) - 1));
        float x = float (left);
        for (std::size_t i = 0; i < r.components.size(); ++i)
        {
            const float w = total > 0.0f ? usable * r.weights[i] / total : 0.0f;
            const int x0 = juce::roundToInt (x), x1 = juce::roundToInt (x + w);
            r.components[i]->setBounds (x0, y, juce::jmax (0, x1 - x0), r.height);
            x += w + float (gapX);
        }
        y += r.height + rowGap;
    }
}
} // namespace vm::ui::panels
