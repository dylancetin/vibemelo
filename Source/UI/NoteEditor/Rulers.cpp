#include "UI/NoteEditor/Rulers.h"
#include "UI/NoteEditor/NoteCanvas.h"

namespace vm::ui::noteeditor
{
void showSnapMenu (AppContext& ctx, juce::Component& target)
{
    juce::PopupMenu menu;
    const auto mode = pitchSnapMode (ctx);
    const auto labels = pitchLabels (ctx);
    menu.addSectionHeader ("Pitch Snap");
    menu.addItem (1, "Off", true, mode == edit::PitchSnap::Off);
    menu.addItem (2, "Semitones", true, mode == edit::PitchSnap::Semitone);
    menu.addItem (3, "Scale Notes", true, mode == edit::PitchSnap::Scale);
    menu.addItem (4, "Chord Tones", true, mode == edit::PitchSnap::ChordTones || mode == edit::PitchSnap::ChordScale);
    menu.addSectionHeader ("Labels");
    menu.addItem (10, "Note Names", true, labels == PitchLabels::NoteNames);
    menu.addItem (11, "Scale Degrees", true, labels == PitchLabels::Degrees);

    auto* context = &ctx;
    juce::Component::SafePointer<juce::Component> safe (&target);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&target), [context, safe] (int result)
    {
        if (safe == nullptr) return; // the editor is gone, and with it the context
        switch (result)
        {
            case 1: setPitchSnapMode (*context, edit::PitchSnap::Off); break;
            case 2: setPitchSnapMode (*context, edit::PitchSnap::Semitone); break;
            case 3: setPitchSnapMode (*context, edit::PitchSnap::Scale); break;
            case 4: setPitchSnapMode (*context, edit::PitchSnap::ChordTones); break;
            case 10: setPitchLabels (*context, PitchLabels::NoteNames); break;
            case 11: setPitchLabels (*context, PitchLabels::Degrees); break;
            default: break;
        }
    });
}

// ---- time ruler ------------------------------------------------------------------------------------------

TimeRuler::TimeRuler (AppContext& c) : ctx (c)
{
    setOpaque (true);
    playhead = ctx.engine.position();
}

void TimeRuler::setPlayhead (double seconds)
{
    if (seconds == playhead) return;
    const auto strip = [this] (double t)
    {
        const double x = ctx.view.xForTime (t);
        if (x > -10.0 && x < getWidth() + 10.0) repaint (juce::Rectangle<int> ((int) std::floor (x) - 8, 0, 17, getHeight()));
    };
    strip (playhead);
    playhead = seconds;
    strip (playhead);
}

void TimeRuler::paint (juce::Graphics& g)
{
    const auto& v = ctx.view;
    const auto h = (float) getHeight();
    g.fillAll (theme::panel);

    // cycle range in the lower half
    const auto range = ctx.engine.cycleRange();
    if (range.end > range.start)
    {
        const auto x0 = (float) v.xForTime (range.start), x1 = (float) v.xForTime (range.end);
        const bool on = ctx.engine.isCycleEnabled();
        const juce::Rectangle<float> band (x0, h * 0.5f, x1 - x0, h * 0.5f - 1.0f);
        g.setColour (on ? theme::accent.withAlpha (0.38f) : theme::textFaint.withAlpha (0.25f));
        g.fillRect (band);
        g.setColour (on ? theme::accent : theme::textFaint);
        g.fillRect (band.withWidth (2.0f));
        g.fillRect (band.withLeft (band.getRight() - 2.0f));
    }

    const auto grid = visibleGrid (ctx, getWidth());
    const double barPx = barPixels (ctx, getWidth()), beatPx = beatPixels (ctx, getWidth());
    int labelEvery = grid.barStep;
    while (barPx * double (labelEvery) < 52.0 && labelEvery < 65536) labelEvery *= 2;
    const bool beatLabels = beatPx >= 46.0;
    const bool subLabels = grid.subdivisions && beatPx * snapGrid (ctx).lengthInBeats() / (4.0 / std::max (1, edit::signatureAtBar (ctx.session.document().tempo, 0).denominator)) >= 90.0;
    const auto& tempo = ctx.session.document().tempo;

    g.setFont (theme::font (11.5f));
    for (const auto& line : grid.lines)
    {
        const auto x = (float) std::floor (v.xForTime (line.seconds));
        if (line.isBar)
        {
            g.setColour (theme::textFaint);
            g.fillRect (juce::Rectangle<float> (x, 4.0f, 1.0f, h - 4.0f));
            if (line.bar % labelEvery == 0)
            {
                g.setColour (theme::text);
                g.drawText (juce::String (line.bar + 1), juce::Rectangle<float> (x + 5.0f, 1.0f, 60.0f, h * 0.55f), juce::Justification::centredLeft, false);
            }
        }
        else if (line.isBeat)
        {
            g.setColour (theme::textFaint.withAlpha (0.8f));
            g.fillRect (juce::Rectangle<float> (x, h - 8.0f, 1.0f, 8.0f));
            if (beatLabels)
            {
                const auto bb = edit::barBeatAtBeat (tempo, line.beat + 1.0e-6);
                g.setColour (theme::textFaint);
                g.drawText (juce::String (bb.bar + 1) + "." + juce::String (bb.beat + 1), juce::Rectangle<float> (x + 5.0f, 1.0f, 60.0f, h * 0.55f),
                            juce::Justification::centredLeft, false);
            }
        }
        else
        {
            g.setColour (theme::textFaint.withAlpha (0.5f));
            g.fillRect (juce::Rectangle<float> (x, h - 4.0f, 1.0f, 4.0f));
            if (subLabels)
            {
                g.setColour (theme::textFaint.withAlpha (0.8f));
                g.drawText (juce::String (edit::formatBarBeat (tempo, line.seconds)), juce::Rectangle<float> (x + 5.0f, 1.0f, 80.0f, h * 0.55f),
                            juce::Justification::centredLeft, false);
            }
        }
    }

    // playhead marker
    const auto px = (float) v.xForTime (playhead);
    if (px > -8.0f && px < (float) getWidth() + 8.0f)
    {
        juce::Path marker;
        marker.startNewSubPath (px - 5.5f, h - 12.0f);
        marker.lineTo (px + 6.5f, h - 12.0f);
        marker.lineTo (px + 6.5f, h - 6.0f);
        marker.lineTo (px + 0.5f, h);
        marker.lineTo (px - 5.5f, h - 6.0f);
        marker.closeSubPath();
        g.setColour (theme::playhead);
        g.fillPath (marker);
    }

    g.setColour (theme::outline);
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
}

void TimeRuler::mouseDown (const juce::MouseEvent& e)
{
    pressX = e.position.x;
    pressTime = ctx.view.timeForX (e.position.x);
    if (e.position.y > (float) getHeight() * 0.5f) mode = Mode::CyclePending;
    else
    {
        mode = Mode::Locate;
        ctx.engine.locate (std::max (0.0, pressTime));
    }
}

void TimeRuler::mouseDrag (const juce::MouseEvent& e)
{
    const double t = ctx.view.timeForX (e.position.x);
    if (mode == Mode::Locate) ctx.engine.locate (std::max (0.0, t));
    else if (mode == Mode::CyclePending && std::abs (e.position.x - pressX) > 3.0f) mode = Mode::Cycle;
    if (mode == Mode::Cycle)
    {
        const double a = std::max (0.0, snapTime (ctx, pressTime, e.mods)), b = std::max (0.0, snapTime (ctx, t, e.mods));
        if (std::abs (b - a) > 1.0e-6)
        {
            ctx.engine.setCycleRange (std::min (a, b), std::max (a, b));
            ctx.engine.setCycleEnabled (true);
        }
        repaint();
        if (auto* parent = getParentComponent()) parent->repaint(); // the canvas tints the range too
    }
}

void TimeRuler::mouseUp (const juce::MouseEvent&)
{
    if (mode == Mode::CyclePending) ctx.engine.locate (std::max (0.0, pressTime));
    mode = Mode::None;
}

void TimeRuler::mouseDoubleClick (const juce::MouseEvent&)
{
    if (ctx.commands.has (Command::ToggleCycle)) ctx.commands.perform (Command::ToggleCycle);
    else ctx.engine.setCycleEnabled (! ctx.engine.isCycleEnabled());
    repaint();
    if (auto* parent = getParentComponent()) parent->repaint();
}

void TimeRuler::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const auto size = canvasSize ? canvasSize() : getLocalBounds();
    // over the ruler the wheel belongs to the time axis: plain wheel scrolls it, with Ctrl / Cmd it zooms
    auto mods = e.mods;
    if (! mods.isCommandDown() && ! mods.isCtrlDown() && ! mods.isAltDown()) mods = mods.withFlags (juce::ModifierKeys::shiftModifier);
    wheelNavigate (ctx, { e.position.x, (float) size.getHeight() * 0.5f }, mods, wheel, size);
}

// ---- pitch ruler -----------------------------------------------------------------------------------------

PitchRuler::PitchRuler (AppContext& c) : ctx (c) { setOpaque (true); }

void PitchRuler::paint (juce::Graphics& g)
{
    const auto& v = ctx.view;
    const auto& scale = ctx.session.document().scale;
    const auto w = (float) getWidth();
    g.fillAll (theme::panel);

    const auto names = edit::pitchClassNames (scale);
    const auto classes = edit::scalePitchClasses (scale);
    const int tonic = edit::wrapPitchClass (scale.tonic);
    const bool degrees = pitchLabels (ctx) == PitchLabels::Degrees;
    const double pps = v.pixelsPerSemitone;
    const int low = (int) std::floor (v.pitchForY (getHeight()) - 0.5), high = (int) std::ceil (v.pitchForY (0.0) + 0.5);
    const float fontSize = (float) juce::jlimit (9.0, 12.5, pps - 2.0);

    for (int m = low; m <= high; ++m)
    {
        const int pc = edit::wrapPitchClass (m);
        const auto it = std::find (classes.begin(), classes.end(), pc);
        const bool inScale = it != classes.end(), isTonic = pc == tonic;
        const auto y0 = (float) v.yForPitch (double (m) + 0.5);
        const juce::Rectangle<float> row (0.0f, y0, w, (float) pps);

        g.setColour (isTonic ? theme::panelRaised : inScale ? theme::panel : theme::window);
        g.fillRect (row);
        if (pps >= 9.0)
        {
            g.setColour (theme::outline.withAlpha (0.6f));
            g.fillRect (juce::Rectangle<float> (0.0f, row.getBottom() - 0.5f, w, 1.0f));
        }
        if (isTonic)
        {
            g.setColour (theme::accent);
            g.fillRect (juce::Rectangle<float> (w - 3.0f, y0 + 1.0f, 3.0f, (float) pps - 2.0f));
        }

        // which rows get a label depends on how much room a row has
        const bool label = isTonic || (inScale && pps >= 8.0) || pps >= 12.0;
        if (! label) continue;
        juce::String text;
        if (degrees)
        {
            if (! inScale) continue;
            text = juce::String (int (it - classes.begin()) + 1);
        }
        else
        {
            text = prettyAccidentals (names[(std::size_t) pc]);
            if (isTonic || pc == 0) text << " " << edit::octaveOf (m);
        }
        g.setColour (isTonic ? theme::text : inScale ? theme::textDim : theme::textFaint);
        g.setFont (theme::font (fontSize, isTonic));
        g.drawText (text, row.withTrimmedLeft (10.0f).withTrimmedRight (6.0f).expanded (0.0f, 4.0f), juce::Justification::centredLeft, false);
    }

    g.setColour (theme::outline);
    g.fillRect (getWidth() - 1, 0, 1, getHeight());
}

void PitchRuler::mouseDown (const juce::MouseEvent& e)
{
    dragged = false;
    pressTop = ctx.view.viewTopPitch;
    pressPitch = ctx.view.pitchForY (e.position.y);
    if (e.mods.isPopupMenu()) showSnapMenu (ctx, *this);
}

void PitchRuler::mouseDrag (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) return;
    if (! dragged && std::abs (e.getDistanceFromDragStartY()) < 3) return;
    dragged = true;
    auto& v = ctx.view;
    const auto size = canvasSize ? canvasSize() : getLocalBounds();
    if (e.mods.isCommandDown() || e.mods.isCtrlDown() || e.mods.isAltDown())
    {
        // zoom around the row that was pressed: dragging up zooms in
        static constexpr double perPixel = 0.012;
        const auto downY = (double) e.getMouseDownY();
        v.pixelsPerSemitone = juce::jlimit (6.0, 120.0, v.pixelsPerSemitone * std::exp (-double (e.getDistanceFromDragStartY() - lastZoomOffset) * perPixel));
        lastZoomOffset = e.getDistanceFromDragStartY();
        v.viewTopPitch = pressPitch + downY / v.pixelsPerSemitone;
    }
    else v.viewTopPitch = pressTop + double (e.getDistanceFromDragStartY()) / v.pixelsPerSemitone;
    constrainView (ctx, size.getWidth(), size.getHeight());
    v.changed();
}

void PitchRuler::mouseUp (const juce::MouseEvent& e)
{
    lastZoomOffset = 0;
    if (dragged || e.mods.isPopupMenu()) return;
    // a click: select the notes of the active track that sit on this row
    const auto* track = ctx.activeTrack();
    if (track == nullptr) return;
    const int row = juce::roundToInt (pressPitch);
    const auto pitches = displayPitches (*track);
    std::set<NoteId> selection;
    if (e.mods.isShiftDown() || e.mods.isCommandDown() || e.mods.isCtrlDown()) selection = ctx.session.selection();
    for (std::size_t i = 0; i < track->notes.size(); ++i)
        if (track->notes[i].kind == NoteKind::Pitched && juce::roundToInt (pitches[i]) == row) selection.insert (track->notes[i].id);
    ctx.session.setSelection (std::move (selection));
}

void PitchRuler::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const auto size = canvasSize ? canvasSize() : getLocalBounds();
    // over the ruler the wheel zooms the pitch axis; with Shift it scrolls
    auto mods = e.mods;
    if (mods.isShiftDown()) mods = mods.withoutFlags (juce::ModifierKeys::shiftModifier);
    else mods = mods.withFlags (juce::ModifierKeys::altModifier).withoutFlags (juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::commandModifier);
    wheelNavigate (ctx, { 0.0f, e.position.y }, mods, wheel, size);
}

// ---- small parts -----------------------------------------------------------------------------------------

void SnapButton::paint (juce::Graphics& g)
{
    g.fillAll (theme::panel);
    const auto mode = pitchSnapMode (ctx);
    const bool on = mode != edit::PitchSnap::Off;
    const juce::String text = mode == edit::PitchSnap::Off ? "Free" : mode == edit::PitchSnap::Semitone ? "Semi" : mode == edit::PitchSnap::Scale ? "Scale" : "Chord";
    auto r = getLocalBounds().toFloat().reduced (4.0f, 3.5f);
    g.setColour (isMouseOver() ? theme::controlHover : theme::control);
    g.fillRoundedRectangle (r, theme::corner);
    g.setColour (on ? theme::accent : theme::textDim);
    g.setFont (theme::font (11.0f, true));
    g.drawText (text, r.withTrimmedLeft (6.0f).withTrimmedRight (13.0f), juce::Justification::centredLeft, false);
    juce::Path chevron;
    const float cx = r.getRight() - 8.0f, cy = r.getCentreY();
    chevron.startNewSubPath (cx - 3.0f, cy - 1.5f);
    chevron.lineTo (cx, cy + 1.5f);
    chevron.lineTo (cx + 3.0f, cy - 1.5f);
    g.setColour (theme::textDim);
    g.strokePath (chevron, juce::PathStrokeType (1.3f));
    g.setColour (theme::outline);
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
    g.fillRect (getWidth() - 1, 0, 1, getHeight());
}

void LaneHeader::paint (juce::Graphics& g)
{
    g.fillAll (theme::panel);
    g.setColour (theme::textFaint);
    g.setFont (theme::font (9.5f, true));
    g.drawText (text, getLocalBounds().withTrimmedLeft (10), juce::Justification::centredLeft, false);
    g.setColour (theme::outline);
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
    g.fillRect (getWidth() - 1, 0, 1, getHeight());
}
} // namespace vm::ui::noteeditor
