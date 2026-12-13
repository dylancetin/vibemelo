#include "TempoLane.h"
#include "Dialogs.h"
#include "DialogPanel.h"
#include "PanelState.h"
#include "Widgets.h"

namespace vm::ui
{
using namespace panels;

namespace
{
constexpr int signatureStrip = 20;
constexpr float handleRadius = 4.5f;

juce::String bpmText (double bpm)
{
    return text::number (bpm, std::abs (bpm - std::round (bpm)) < 0.005 ? 0 : std::abs (bpm * 10.0 - std::round (bpm * 10.0)) < 0.05 ? 1 : 2);
}

/** Grid for tempo changes: the session's snap grid, but never finer than quarter notes (a tempo change in the
    middle of a beat is rarely meant; Alt while dragging places it freely). */
edit::Grid snapGrid (const SnapSettings& s)
{
    edit::Grid g { 4, edit::GridFeel::Straight };
    if (s.gridBeats >= 1.0)
    {
        const double division = 4.0 / s.gridBeats;
        if (division >= 0.99 && std::abs (division - std::round (division)) < 1.0e-6) g.division = int (std::round (division));
    }
    return g;
}

bool parseSignature (const juce::String& s, int& numerator, int& denominator)
{
    const auto parts = juce::StringArray::fromTokens (s.trim(), "/: ", {});
    juce::StringArray nonEmpty;
    for (const auto& p : parts)
        if (p.isNotEmpty()) nonEmpty.add (p);
    if (nonEmpty.size() != 2) return false;
    numerator = nonEmpty[0].getIntValue();
    denominator = nonEmpty[1].getIntValue();
    const bool powerOfTwo = denominator >= 1 && denominator <= 64 && (denominator & (denominator - 1)) == 0;
    return numerator >= 1 && numerator <= 64 && powerOfTwo;
}
} // namespace

TempoLane::TempoLane (AppContext& c) : ctx (c), session (c.session)
{
    setOpaque (true);
    setTooltip ("Double-click to add a tempo change. Drag a handle sideways to move it or up and down to change the tempo; drag a line to change that tempo. Right-click for more.");
    editor.setFont (theme::font (12.0f));
    editor.setJustification (juce::Justification::centred);
    editor.setColour (juce::TextEditor::backgroundColourId, theme::window);
    editor.setColour (juce::TextEditor::textColourId, theme::text);
    editor.setColour (juce::TextEditor::highlightColourId, theme::accentDeep);
    editor.setColour (juce::TextEditor::highlightedTextColourId, theme::text);
    editor.setColour (juce::TextEditor::outlineColourId, theme::accentDeep);
    editor.setColour (juce::TextEditor::focusedOutlineColourId, theme::accent);
    editor.setColour (juce::CaretComponent::caretColourId, theme::accent);
    editor.setSelectAllWhenFocused (true);
    editor.onReturnKey = [this] { finishTyping (true); };
    editor.onEscapeKey = [this] { finishTyping (false); };
    editor.onFocusLost = [this] { finishTyping (true); };
    addChildComponent (editor);

    session.addListener (this);
    ctx.view.addChangeListener (this);
    addHostHint (c, *this);
    updateRange();
}

TempoLane::~TempoLane()
{
    removeHostHint (*this);
    ctx.view.removeChangeListener (this);
    session.removeListener (this);
}

// ---- geometry --------------------------------------------------------------------------------------------

juce::Rectangle<int> TempoLane::curveArea() const { return getLocalBounds().withTrimmedBottom (signatureStrip).reduced (0, 7); }
juce::Rectangle<int> TempoLane::signatureArea() const { return getLocalBounds().removeFromBottom (signatureStrip); }

void TempoLane::updateRange()
{
    if (gestureStarted) return; // the scale holds still during a drag, so the line stays under the mouse
    const auto& tempos = session.document().tempo.tempos;
    double lo = tempos.front().bpm, hi = lo;
    for (const auto& t : tempos)
    {
        lo = juce::jmin (lo, t.bpm);
        hi = juce::jmax (hi, t.bpm);
    }
    const double pad = juce::jmax (25.0, (hi - lo) * 0.3);
    const double newLo = juce::jmax (0.0, std::floor ((lo - pad) / 10.0) * 10.0);
    const double newHi = std::ceil ((hi + pad) / 10.0) * 10.0;
    rangeLo = newLo;
    rangeHi = newHi;
}

double TempoLane::yForBpm (double bpm) const
{
    const auto a = curveArea();
    return double (a.getY()) + (rangeHi - bpm) / (rangeHi - rangeLo) * double (a.getHeight());
}

double TempoLane::bpmForY (double y) const
{
    const auto a = curveArea();
    return rangeHi - (y - double (a.getY())) / double (juce::jmax (1, a.getHeight())) * (rangeHi - rangeLo);
}

double TempoLane::xForBeat (double beat) const { return ctx.view.xForTime (session.document().tempo.secondsAtBeat (beat)); }

juce::Rectangle<float> TempoLane::labelBounds (int index) const
{
    const auto& tempos = session.document().tempo.tempos;
    if (index < 0 || index >= int (tempos.size())) return {};
    const auto& t = tempos[(std::size_t) index];
    const float x = juce::jmax (8.0f, float (xForBeat (t.beat)) + 8.0f);
    const float y = float (yForBpm (t.bpm));
    const float w = float (juce::GlyphArrangement::getStringWidthInt (theme::font (11.5f), bpmText (t.bpm))) + 8.0f;
    const bool above = y - 17.0f >= 1.0f;
    return { x, above ? y - 17.0f : y + 3.0f, w, 14.0f };
}

juce::Rectangle<float> TempoLane::signatureBounds (int index) const
{
    const auto& map = session.document().tempo;
    if (index < 0 || index >= int (map.signatures.size())) return {};
    const auto& s = map.signatures[(std::size_t) index];
    const auto area = signatureArea();
    const float x = juce::jmax (index == 0 ? 4.0f : -1000.0f, float (xForBeat (edit::beatAtBar (map, s.bar))) + 3.0f);
    const float w = float (juce::GlyphArrangement::getStringWidthInt (theme::font (11.5f, true), signatureText (s))) + 10.0f;
    return { x, float (area.getY()) + 3.0f, w, float (area.getHeight()) - 6.0f };
}

int TempoLane::barAt (float x) const
{
    const auto& map = session.document().tempo;
    return juce::jmax (0, edit::barAtBeat (map, map.beatAtSeconds (ctx.view.timeForX (double (x)))));
}

double TempoLane::snappedBeat (double beat) const
{
    const auto snap = session.snap();
    if (! snap.timeSnap) return beat;
    return edit::snapBeatToGrid (session.document().tempo, beat, snapGrid (snap));
}

TempoLane::Hit TempoLane::hitTest (juce::Point<float> p) const
{
    const auto& map = session.document().tempo;
    if (signatureArea().toFloat().contains (p))
    {
        for (int i = int (map.signatures.size()); --i >= 0;)
            if (signatureBounds (i).expanded (2.0f).contains (p)) return { Part::Signature, i };
        return {};
    }
    const int n = int (map.tempos.size());
    for (int i = n; --i >= 0;)
    {
        const auto& t = map.tempos[(std::size_t) i];
        const juce::Point<float> h (float (xForBeat (t.beat)), float (yForBpm (t.bpm)));
        if (h.getDistanceFrom (p) <= handleRadius + 3.5f) return { Part::Handle, i };
    }
    for (int i = n; --i >= 0;)
        if (labelBounds (i).contains (p)) return { Part::Label, i };
    for (int i = n; --i >= 0;)
    {
        const auto& t = map.tempos[(std::size_t) i];
        const float x0 = float (xForBeat (t.beat));
        const float x1 = i + 1 < n ? float (xForBeat (map.tempos[(std::size_t) i + 1].beat)) : float (getWidth()) + 1.0f;
        if (p.x >= x0 && p.x < x1 && std::abs (p.y - float (yForBpm (t.bpm))) <= 5.0f) return { Part::Line, i };
    }
    return {};
}

void TempoLane::setHover (Hit h)
{
    if (h.part == hover.part && h.index == hover.index) return;
    hover = h;
    setMouseCursor (h.part == Part::Line ? juce::MouseCursor::UpDownResizeCursor
                    : h.part == Part::Handle ? (h.index == 0 ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::UpDownLeftRightResizeCursor)
                    : h.part == Part::Label || h.part == Part::Signature ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    repaint();
}

// ---- painting --------------------------------------------------------------------------------------------

void TempoLane::paint (juce::Graphics& g)
{
    const auto& map = session.document().tempo;
    const auto& view = ctx.view;
    const auto curve = curveArea();
    const auto strip = signatureArea();
    const float width = float (getWidth());

    g.fillAll (theme::panelRaised);
    g.setColour (theme::panel);
    g.fillRect (strip);

    // before the project start
    const float zeroX = float (view.xForTime (0.0));
    if (zeroX > 0.0f)
    {
        g.setColour (theme::window.withAlpha (0.55f));
        g.fillRect (0.0f, 0.0f, juce::jmin (zeroX, width), float (getHeight()));
    }

    // bar and beat lines (only as dense as is readable)
    const double t0 = juce::jmax (0.0, view.timeForX (0.0)), t1 = view.timeForX (double (width));
    if (t1 > t0)
    {
        const double barSeconds = edit::barLengthInBeats (edit::signatureAtBar (map, barAt (0.0f))) * 60.0 / map.bpmAtBeat (map.beatAtSeconds (t0));
        const double barPixels = barSeconds * view.pixelsPerSecond;
        const bool beats = barPixels >= 70.0;
        const int barStep = barPixels >= 9.0 ? 1 : barPixels >= 4.5 ? 2 : barPixels >= 2.2 ? 4 : barPixels >= 1.1 ? 8 : 16;
        const auto lines = edit::gridLines (map, beats ? edit::Grid { 4, edit::GridFeel::Straight } : edit::Grid { 0, edit::GridFeel::Straight }, t0, t1, 4000);
        for (const auto& l : lines)
        {
            if (! l.isBar && ! (beats && l.isBeat)) continue;
            if (l.isBar && l.bar % barStep != 0) continue;
            const float x = float (view.xForTime (l.seconds));
            g.setColour (l.isBar ? theme::gridBar : theme::gridBeat);
            g.fillRect (x, 0.0f, 1.0f, float (strip.getY()));
        }
    }

    // tempo scale
    const double span = rangeHi - rangeLo;
    const double step = span <= 40.0 ? 10.0 : span <= 120.0 ? 20.0 : span <= 300.0 ? 50.0 : 100.0;
    g.setFont (theme::font (10.0f));
    for (double b = std::ceil (rangeLo / step) * step; b <= rangeHi + 1.0e-6; b += step)
    {
        const float y = float (yForBpm (b));
        if (y < float (curve.getY()) - 4.0f || y > float (curve.getBottom()) + 4.0f) continue;
        g.setColour (theme::gridBeat.withAlpha (0.8f));
        g.fillRect (0.0f, y, width, 1.0f);
        g.setColour (theme::textFaint);
        g.drawText (juce::String (juce::roundToInt (b)), getWidth() - 31, juce::roundToInt (y) - 11, 26, 10, juce::Justification::centredRight, false);
    }

    // the tempo line
    const int n = int (map.tempos.size());
    const float bottom = float (strip.getY());
    juce::Path line;
    for (int i = 0; i < n; ++i)
    {
        const auto& t = map.tempos[(std::size_t) i];
        const float x0 = float (xForBeat (t.beat));
        const float x1 = i + 1 < n ? float (xForBeat (map.tempos[(std::size_t) i + 1].beat)) : width + 2.0f;
        const float y = float (yForBpm (t.bpm));
        if (x1 >= 0.0f && x0 <= width)
        {
            const float left = juce::jmax (x0, -2.0f), right = juce::jmin (x1, width + 2.0f);
            const bool hot = (hover.part == Part::Line || hover.part == Part::Handle || hover.part == Part::Label) && hover.index == i;
            g.setColour (theme::accent.withAlpha (hot ? 0.22f : 0.12f));
            g.fillRect (left, y, right - left, juce::jmax (0.0f, bottom - y));
        }
        if (i == 0) line.startNewSubPath (x0, y);
        else line.lineTo (x0, y);
        line.lineTo (x1, y);
    }
    g.setColour (theme::accent);
    g.strokePath (line, juce::PathStrokeType (1.6f));

    // handles and values
    g.setFont (theme::font (11.5f));
    float lastLabelRight = -1000.0f;
    for (int i = 0; i < n; ++i)
    {
        const auto& t = map.tempos[(std::size_t) i];
        const float x = float (xForBeat (t.beat)), y = float (yForBpm (t.bpm));
        const bool hot = (hover.part == Part::Handle || hover.part == Part::Label) && hover.index == i;
        const bool active = pressed.index == i && dragMode != DragMode::None && pressed.part != Part::Signature;
        if (x >= -8.0f && x <= width + 8.0f)
        {
            const float r = handleRadius + (hot || active ? 1.5f : 0.0f);
            g.setColour (theme::panelRaised);
            g.fillEllipse (x - r - 1.5f, y - r - 1.5f, 2.0f * r + 3.0f, 2.0f * r + 3.0f);
            g.setColour (hot || active ? theme::noteFillLight : theme::accent);
            g.fillEllipse (x - r, y - r, 2.0f * r, 2.0f * r);
        }
        if (typing == Typing::Tempo && typingIndex == i) continue;
        const auto lb = labelBounds (i);
        const float nextX = i + 1 < n ? float (xForBeat (map.tempos[(std::size_t) i + 1].beat)) : width + 1000.0f;
        const bool room = lb.getX() >= lastLabelRight + 4.0f && lb.getRight() <= nextX + 2.0f && nextX > 30.0f;
        if ((room || hot || active) && lb.getRight() > 0.0f && lb.getX() < width)
        {
            if (hot || active)
            {
                g.setColour (theme::popup);
                g.fillRoundedRectangle (lb, 3.0f);
            }
            g.setColour (hot || active ? theme::text : theme::textDim);
            g.drawText (bpmText (t.bpm), lb, juce::Justification::centred, false);
            lastLabelRight = lb.getRight();
        }
    }

    // time signatures
    g.setColour (theme::outline);
    g.fillRect (0, strip.getY(), getWidth(), 1);
    g.setFont (theme::font (11.5f, true));
    for (int i = 0; i < int (map.signatures.size()); ++i)
    {
        if (typing == Typing::Signature && typingIndex == map.signatures[(std::size_t) i].bar) continue;
        const auto sb = signatureBounds (i);
        if (sb.getRight() < 0.0f || sb.getX() > width) continue;
        const bool hot = hover.part == Part::Signature && hover.index == i;
        g.setColour (hot ? theme::controlHover : theme::control);
        g.fillRoundedRectangle (sb, 3.0f);
        g.setColour (hot ? theme::text : theme::textDim);
        g.drawText (signatureText (map.signatures[(std::size_t) i]), sb, juce::Justification::centred, false);
    }
    g.setColour (theme::outline);
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
}

void TempoLane::resized() { finishTyping (false); }

// ---- listeners -------------------------------------------------------------------------------------------

void TempoLane::documentChanged (const DocumentChange& change)
{
    if (! change.contextChanged && change.kind != DocumentChange::Kind::Reset && change.kind != DocumentChange::Kind::Undo
        && change.kind != DocumentChange::Kind::Redo)
        return;
    if (change.kind == DocumentChange::Kind::Reset)
    {
        dragMode = DragMode::None;
        gestureStarted = false;
        finishTyping (false);
    }
    updateRange();
    repaint();
}

void TempoLane::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (typing != Typing::None) finishTyping (false);
    repaint();
}

// ---- mouse -----------------------------------------------------------------------------------------------

void TempoLane::mouseMove (const juce::MouseEvent& e) { setHover (hitTest (e.position)); }
void TempoLane::mouseExit (const juce::MouseEvent&) { setHover ({}); }

void TempoLane::mouseDown (const juce::MouseEvent& e)
{
    finishTyping (true);
    const auto hit = hitTest (e.position);
    setHover (hit);
    pressed = {};
    dragMode = DragMode::None;
    gestureStarted = false;
    if (e.mods.isPopupMenu())
    {
        showMenu (e.position, hit);
        return;
    }
    if (hit.part != Part::Handle && hit.part != Part::Line) return;
    const auto& map = session.document().tempo;
    pressed = hit;
    dragBase = map;
    dragStartBpm = map.tempos[(std::size_t) hit.index].bpm;
    dragMode = hit.part == Part::Line || hit.index == 0 ? DragMode::Value : DragMode::Undecided;
}

void TempoLane::mouseDrag (const juce::MouseEvent& e)
{
    if (dragMode == DragMode::None || pressed.index < 0) return;
    if (! gestureStarted)
    {
        if (e.getDistanceFromDragStart() < 3) return;
        gestureStarted = true;
        if (dragMode == DragMode::Undecided)
            dragMode = std::abs (e.getDistanceFromDragStartX()) > std::abs (e.getDistanceFromDragStartY()) ? DragMode::Position : DragMode::Value;
        session.beginGesture (dragMode == DragMode::Position ? "Move Tempo Change" : "Change Tempo");
    }
    applyDrag (e);
}

void TempoLane::applyDrag (const juce::MouseEvent& e)
{
    const int index = pressed.index;
    const auto timing = noteTimingPreference (session);
    if (dragMode == DragMode::Position)
    {
        // Where the mouse is, measured in the tempo of the segment before the change being moved.
        const auto& prev = dragBase.tempos[(std::size_t) index - 1];
        const double seconds = ctx.view.timeForX (double (e.position.x));
        double beat = prev.beat + (seconds - dragBase.secondsAtBeat (prev.beat)) * prev.bpm / 60.0;
        if (session.snap().timeSnap && ! e.mods.isAltDown()) beat = edit::snapBeatToGrid (dragBase, beat, snapGrid (session.snap()));
        session.updateGesture ([&] (Document& d)
        {
            edit::moveTempoChange (d, index, beat, timing);
            return RenderRanges {};
        });
    }
    else
    {
        // Relative to where the drag started, so that grabbing a line off-centre does not make it jump.
        double bpm = dragStartBpm + (bpmForY (double (e.position.y)) - bpmForY (double (e.getMouseDownY())));
        bpm = e.mods.isShiftDown() ? std::round (bpm * 100.0) / 100.0 : std::round (bpm * 2.0) / 2.0;
        bpm = juce::jlimit (edit::kMinBpm, edit::kMaxBpm, bpm);
        session.updateGesture ([&] (Document& d)
        {
            edit::setTempoChangeBpm (d, index, bpm, timing);
            return RenderRanges {};
        });
    }
}

void TempoLane::mouseUp (const juce::MouseEvent& e)
{
    const bool wasDragging = gestureStarted && session.isGestureActive();
    gestureStarted = false;
    dragMode = DragMode::None;
    if (wasDragging) session.endGesture();
    pressed = {};
    updateRange();
    setHover (hitTest (e.position));
    repaint();
}

void TempoLane::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) return;
    const auto hit = hitTest (e.position);
    const auto& map = session.document().tempo;
    switch (hit.part)
    {
        case Part::Handle:
            if (hit.index >= 1) removeChange (hit.index);
            else beginTyping (Typing::Tempo, 0, labelBounds (0).toNearestInt(), bpmText (map.tempos.front().bpm));
            break;
        case Part::Label:
            beginTyping (Typing::Tempo, hit.index, labelBounds (hit.index).toNearestInt(), bpmText (map.tempos[(std::size_t) hit.index].bpm));
            break;
        case Part::Signature:
            beginTyping (Typing::Signature, map.signatures[(std::size_t) hit.index].bar, signatureBounds (hit.index).toNearestInt(),
                         signatureText (map.signatures[(std::size_t) hit.index]));
            break;
        case Part::Line:
        case Part::None:
            if (signatureArea().contains (e.getPosition()))
            {
                const int bar = barAt (e.position.x);
                const float x = float (xForBeat (edit::beatAtBar (map, bar)));
                beginTyping (Typing::Signature, bar, juce::Rectangle<int> (juce::roundToInt (x) + 3, signatureArea().getY() + 2, 44, signatureStrip - 4),
                             signatureText (edit::signatureAtBar (map, bar)));
            }
            else
                addChangeAt (e.position.x);
            break;
    }
}

// ---- actions ---------------------------------------------------------------------------------------------

void TempoLane::addChangeAt (float x)
{
    const auto& map = session.document().tempo;
    const double beat = snappedBeat (map.beatAtSeconds (ctx.view.timeForX (double (x))));
    if (beat <= 0.0) return;
    const double bpm = map.bpmAtBeat (beat);
    const auto timing = noteTimingPreference (session);
    session.perform ("Add Tempo Change", [&] (Document& d)
    {
        edit::insertTempoChange (d, beat, bpm, timing);
        return RenderRanges {};
    });
    repaint();
}

void TempoLane::removeChange (int index)
{
    const auto timing = noteTimingPreference (session);
    session.perform ("Remove Tempo Change", [&] (Document& d)
    {
        edit::removeTempoChange (d, index, timing);
        return RenderRanges {};
    });
    setHover ({});
}

void TempoLane::setSignature (int bar, int numerator, int denominator)
{
    session.perform ("Time Signature", [&] (Document& d)
    {
        edit::setTimeSignature (d, bar, numerator, denominator);
        return RenderRanges {};
    });
}

void TempoLane::showMenu (juce::Point<float> p, Hit hit)
{
    const auto& map = session.document().tempo;
    const bool inStrip = signatureArea().toFloat().contains (p);
    const int bar = hit.part == Part::Signature ? map.signatures[(std::size_t) hit.index].bar : barAt (p.x);
    const auto current = edit::signatureAtBar (map, bar);
    bool changeAtBar = false;
    for (const auto& s : map.signatures) changeAtBar = changeAtBar || (s.bar == bar && bar > 0);
    const int tempoIndex = hit.part == Part::Handle || hit.part == Part::Line || hit.part == Part::Label
                               ? hit.index
                               : edit::tempoIndexAtBeat (map, map.beatAtSeconds (ctx.view.timeForX (double (p.x))));
    const bool onTempo = ! inStrip;
    const bool keepMusical = noteTimingPreference (session) == edit::NoteTiming::KeepMusicalPosition;

    static const std::array<std::pair<int, int>, 9> common { { { 2, 4 }, { 3, 4 }, { 4, 4 }, { 5, 4 }, { 6, 8 }, { 7, 8 }, { 9, 8 }, { 12, 8 }, { 2, 2 } } };
    juce::PopupMenu signatures;
    for (std::size_t i = 0; i < common.size(); ++i)
        signatures.addItem (100 + int (i), juce::String (common[i].first) + "/" + juce::String (common[i].second), true,
                            current.numerator == common[i].first && current.denominator == common[i].second);
    signatures.addSeparator();
    signatures.addItem (3, "Other" + juce::String::fromUTF8 ("\xe2\x80\xa6"));
    signatures.addItem (4, "Remove this signature change", changeAtBar);

    juce::PopupMenu m;
    if (onTempo)
    {
        m.addSectionHeader (bpmText (map.tempos[(std::size_t) tempoIndex].bpm) + " bpm");
        m.addItem (1, "Add tempo change here", hit.part != Part::Handle);
        m.addItem (5, "Type tempo" + juce::String::fromUTF8 ("\xe2\x80\xa6"));
        m.addItem (2, "Remove tempo change", tempoIndex >= 1 && hit.part != Part::None);
        m.addSeparator();
    }
    m.addSubMenu ("Time signature from bar " + juce::String (bar + 1), signatures);
    m.addSeparator();
    m.addSectionHeader ("When the tempo changes, notes");
    m.addItem (6, "Keep their time", true, ! keepMusical);
    m.addItem (7, "Keep their bar position", true, keepMusical);
    m.addSeparator();
    m.addItem (8, "Tempo and time signature" + juce::String::fromUTF8 ("\xe2\x80\xa6"));

    const juce::Component::SafePointer<TempoLane> safe (this);
    const auto screen = localPointToGlobal (p.toInt());
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withTargetScreenArea ({ screen.x, screen.y, 1, 1 }),
                     [safe, p, bar, tempoIndex] (int chosen)
                     {
                         if (safe == nullptr || chosen == 0) return;
                         // Act once the menu window is gone, so that an inline editor can take the keyboard.
                         juce::Timer::callAfterDelay (40, [safe, p, bar, tempoIndex, result = chosen]
                         {
                         if (safe == nullptr) return;
                         auto& lane = *safe;
                         const auto& tempoMap = lane.session.document().tempo;
                         if (result >= 100 && result < 100 + int (common.size()))
                         {
                             const auto& s = common[(std::size_t) (result - 100)];
                             lane.setSignature (bar, s.first, s.second);
                             return;
                         }
                         switch (result)
                         {
                             case 1: lane.addChangeAt (p.x); break;
                             case 2: lane.removeChange (tempoIndex); break;
                             case 3:
                             {
                                 const float x = float (lane.xForBeat (edit::beatAtBar (tempoMap, bar)));
                                 lane.beginTyping (Typing::Signature, bar,
                                                   juce::Rectangle<int> (juce::jmax (4, juce::roundToInt (x) + 3), lane.signatureArea().getY() + 2, 44, signatureStrip - 4),
                                                   signatureText (edit::signatureAtBar (tempoMap, bar)));
                                 break;
                             }
                             case 4:
                                 lane.session.perform ("Remove Time Signature", [&] (Document& d)
                                 {
                                     edit::removeTimeSignature (d, bar);
                                     return RenderRanges {};
                                 });
                                 break;
                             case 5:
                                 if (tempoIndex >= 0 && tempoIndex < int (tempoMap.tempos.size()))
                                     lane.beginTyping (Typing::Tempo, tempoIndex, lane.labelBounds (tempoIndex).toNearestInt(),
                                                       bpmText (tempoMap.tempos[(std::size_t) tempoIndex].bpm));
                                 break;
                             case 6: setNoteTimingPreference (lane.session, edit::NoteTiming::KeepSeconds); break;
                             case 7: setNoteTimingPreference (lane.session, edit::NoteTiming::KeepMusicalPosition); break;
                             case 8: showTempoDialog (lane.ctx, nullptr); break;
                             default: break;
                         }
                         });
                     });
}

// ---- typing a tempo or a signature ----------------------------------------------------------------------

void TempoLane::beginTyping (Typing what, int index, juce::Rectangle<int> where, const juce::String& initial)
{
    finishTyping (true);
    typing = what;
    typingIndex = index;
    auto b = where.withSizeKeepingCentre (juce::jmax (52, where.getWidth() + 14), 20);
    b.setX (juce::jlimit (2, juce::jmax (2, getWidth() - b.getWidth() - 2), b.getX()));
    b.setY (juce::jlimit (1, juce::jmax (1, getHeight() - b.getHeight() - 1), b.getY()));
    editor.setBounds (b);
    editor.setText (initial, false);
    editor.setVisible (true);
    editor.grabKeyboardFocus();
    editor.selectAll();
    repaint();
}

void TempoLane::finishTyping (bool commit)
{
    if (finishingTyping || typing == Typing::None) return;
    finishingTyping = true;
    const auto what = typing;
    const int index = typingIndex;
    const auto typed = editor.getText().trim();
    typing = Typing::None;
    typingIndex = -1;
    editor.setVisible (false);
    finishingTyping = false;
    repaint();
    if (! commit || typed.isEmpty()) return;

    if (what == Typing::Tempo)
    {
        double bpm = 0.0;
        if (! text::parseNumber (typed, bpm) || index < 0 || index >= int (session.document().tempo.tempos.size())) return;
        const auto timing = noteTimingPreference (session);
        session.perform ("Change Tempo", [&] (Document& d)
        {
            edit::setTempoChangeBpm (d, index, juce::jlimit (edit::kMinBpm, edit::kMaxBpm, bpm), timing);
            return RenderRanges {};
        });
    }
    else if (what == Typing::Signature)
    {
        int numerator = 0, denominator = 0;
        if (parseSignature (typed, numerator, denominator)) setSignature (index, numerator, denominator);
    }
}
} // namespace vm::ui
