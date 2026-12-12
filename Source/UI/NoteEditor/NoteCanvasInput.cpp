// NoteCanvas: notifications, hit testing, tools, selection, keyboard, context menu.
#include "UI/NoteEditor/NoteCanvas.h"

namespace vm::ui::noteeditor
{
namespace
{
    constexpr float kDragThreshold = 3.0f;
    constexpr float kEdgeSlop = 4.5f;

    bool joined (const Note& a, const Note& b) { return std::abs (b.start - a.end) <= edit::kJoinTolerance; }

    juce::String signedText (double value, int decimals, const juce::String& unit)
    {
        // (juce::String (double, 0) would mean "as many decimals as it takes")
        const auto number = decimals > 0 ? juce::String (std::abs (value), decimals) : juce::String (juce::roundToInt (std::abs (value)));
        return (value >= 0.0 ? "+" : "-") + number + " " + unit;
    }

    struct MenuEntry
    {
        Command command;
        const char* name;
    };
    constexpr int kCommandBase = 1000, kToolBase = 2000, kSplitHere = 3000, kSnapPitch = 3001;
}

void wheelNavigate (AppContext& ctx, juce::Point<float> position, const juce::ModifierKeys& mods, const juce::MouseWheelDetails& wheel,
                    juce::Rectangle<int> canvasSize)
{
    auto& v = ctx.view;
    float dx = wheel.deltaX, dy = wheel.deltaY;
    if (mods.isCommandDown() || mods.isCtrlDown())
    {
        const float amount = std::abs (dy) >= std::abs (dx) ? dy : dx;
        const double t = v.timeForX (position.x);
        v.pixelsPerSecond = juce::jlimit (4.0, 4000.0, v.pixelsPerSecond * std::exp (double (amount) * 0.9));
        v.viewStart = t - double (position.x) / v.pixelsPerSecond;
    }
    else if (mods.isAltDown())
    {
        const double p = v.pitchForY (position.y);
        v.pixelsPerSemitone = juce::jlimit (6.0, 120.0, v.pixelsPerSemitone * std::exp (double (dy) * 0.9));
        v.viewTopPitch = p + double (position.y) / v.pixelsPerSemitone;
    }
    else
    {
        if (mods.isShiftDown() && dx == 0.0f) { dx = dy; dy = 0.0f; }
        v.viewStart -= double (dx) * 320.0 / v.pixelsPerSecond;
        v.viewTopPitch += double (dy) * 260.0 / v.pixelsPerSemitone;
    }
    constrainView (ctx, canvasSize.getWidth(), canvasSize.getHeight());
    v.changed();
}

NoteCanvas::NoteCanvas (AppContext& c) : ctx (c)
{
    setOpaque (true);
    setWantsKeyboardFocus (true);
    setMouseClickGrabsKeyboardFocus (true);
    paintStats = juce::SystemStats::getEnvironmentVariable ("VIBEMELO_PAINT_STATS", {}).isNotEmpty();
    playhead = ctx.engine.position();
    activeTrackChanged();
}

NoteCanvas::~NoteCanvas()
{
    if (drag.gesture && ctx.session.isGestureActive()) ctx.session.endGesture();
}

// ---- notifications -------------------------------------------------------------------------------------

void NoteCanvas::documentChanged (const DocumentChange& change)
{
    const auto* track = ctx.activeTrack();
    activePitches = track != nullptr ? displayPitches (*track) : std::vector<float>();
    referencePitches.clear();
    if (++changesSincePrune > 200 || change.kind == DocumentChange::Kind::Reset || change.trackListChanged)
    {
        geometry.prune (ctx.session.document());
        changesSincePrune = 0;
    }

    bool everything = change.kind == DocumentChange::Kind::Reset || change.trackListChanged || change.trackPropertiesChanged || change.contextChanged
                      || track == nullptr;
    if (! everything)
        for (const auto& r : change.ranges)
        {
            const auto* t = ctx.session.document().findTrack (r.track);
            if (t == nullptr || (t->id != track->id && ! t->showAsReference)) continue;
            if (r.end - r.start > 1.0e6) { everything = true; break; }
            repaintTimeRange (r.start, r.end);
        }
    if (everything) repaint();
    hover = hitTest (getMouseXYRelative().toFloat());
}

void NoteCanvas::selectionChanged()
{
    const auto& now = ctx.session.selection();
    std::vector<NoteId> changed;
    std::set_symmetric_difference (now.begin(), now.end(), shownSelection.begin(), shownSelection.end(), std::back_inserter (changed));
    shownSelection = now;
    if (changed.size() > 40) { repaint(); return; }
    for (const auto id : changed) repaintNote (id);
}

void NoteCanvas::activeTrackChanged()
{
    const auto* track = ctx.activeTrack();
    activePitches = track != nullptr ? displayPitches (*track) : std::vector<float>();
    referencePitches.clear();
    shownSelection = ctx.session.selection();
    hover = Hit();
    focusNote = 0;
    repaint();
}

void NoteCanvas::settingsChanged() { repaint(); }

void NoteCanvas::viewChanged()
{
    if (drag.kind == DragKind::None) setMouseCursor (cursorFor (hover = hitTest (getMouseXYRelative().toFloat())));
    repaint();
}

void NoteCanvas::setPlayhead (double seconds)
{
    if (seconds == playhead) return;
    const auto strip = [this] (double t)
    {
        const double x = ctx.view.xForTime (t);
        if (x > -4.0 && x < getWidth() + 4.0) repaint (juce::Rectangle<int> ((int) std::floor (x) - 2, 0, 5, getHeight()));
    };
    strip (playhead);
    playhead = seconds;
    strip (playhead);
}

void NoteCanvas::jobsChanged() { repaint (statusBounds().expanded (4)); }

void NoteCanvas::renderProgressChanged()
{
    if (pendingAudition != 0 && ctx.engine.pendingRenderWork() == 0)
    {
        ctx.engine.auditionNote (ctx.session.activeTrackId(), pendingAudition);
        pendingAudition = 0;
    }
}

void NoteCanvas::setFileDragHover (bool on)
{
    if (fileHover == on) return;
    fileHover = on;
    repaint();
}

void NoteCanvas::reveal (double start, double end, double midiPitch)
{
    auto& v = ctx.view;
    const double visible = getWidth() / v.pixelsPerSecond, margin = 30.0 / v.pixelsPerSecond;
    bool moved = false;
    if (start < v.viewStart + margin) { v.viewStart = start - visible * 0.2; moved = true; }
    else if (end > v.viewStart + visible - margin) { v.viewStart = std::min (start - visible * 0.2, end - visible * 0.8); moved = true; }
    const double rows = getHeight() / v.pixelsPerSemitone;
    if (midiPitch > v.viewTopPitch - 1.5) { v.viewTopPitch = midiPitch + rows * 0.3; moved = true; }
    else if (midiPitch < v.viewTopPitch - rows + 1.5) { v.viewTopPitch = midiPitch + rows * 0.7; moved = true; }
    if (! moved) return;
    constrainView (ctx, getWidth(), getHeight());
    v.changed();
}

// ---- hit testing -----------------------------------------------------------------------------------------

NoteCanvas::Hit NoteCanvas::hitTest (juce::Point<float> p) const
{
    Hit h;
    const auto* track = ctx.activeTrack();
    const auto& v = ctx.view;
    const auto tool = v.tool;
    if (track == nullptr || track->notes.empty() || activePitches.size() != track->notes.size() || tool == Tool::Scroll || tool == Tool::Zoom) return h;
    if (! getLocalBounds().toFloat().contains (p)) return h;

    const double slop = double (kEdgeSlop) / v.pixelsPerSecond, t = v.timeForX (p.x);
    auto [first, last] = visibleNotes (*track, t - slop, t + slop);
    const float band = bandHalfHeight();
    const int count = (int) track->notes.size();

    // boundaries between joined notes
    if (tool == Tool::Separation || tool == Tool::Main)
        for (int i = std::max (0, first - 1); i < last && i + 1 < count; ++i)
        {
            const auto& a = track->notes[(std::size_t) i];
            const auto& b = track->notes[(std::size_t) i + 1];
            if (! joined (a, b) || std::abs (p.x - (float) v.xForTime (a.end)) > kEdgeSlop) continue;
            const auto ya = (float) v.yForPitch (activePitches[(std::size_t) i]), yb = (float) v.yForPitch (activePitches[(std::size_t) i + 1]);
            const bool inside = tool == Tool::Separation ? p.y >= std::min (ya, yb) - band && p.y <= std::max (ya, yb) + band
                                                         : (p.y >= ya - band && p.y < ya - band * 0.3f) || (p.y >= yb - band && p.y < yb - band * 0.3f);
            if (! inside) continue;
            h.index = i;
            h.id = a.id;
            h.zone = Zone::Separation;
            h.sepLeft = a.id;
            h.sepRight = b.id;
            return h;
        }

    // the note under the pointer, or the nearest one within a few pixels
    int best = -1;
    float bestDistance = kEdgeSlop;
    for (int i = first; i < last; ++i)
    {
        const auto& n = track->notes[(std::size_t) i];
        const auto x0 = (float) v.xForTime (n.start), x1 = (float) v.xForTime (n.end);
        const float d = p.x < x0 ? x0 - p.x : p.x > x1 ? p.x - x1 : 0.0f;
        if (d > bestDistance || std::abs (p.y - (float) v.yForPitch (activePitches[(std::size_t) i])) > band) continue;
        if (best < 0 || d < bestDistance) { best = i; bestDistance = d; }
    }
    if (best < 0) return h;

    const auto& n = track->notes[(std::size_t) best];
    const auto x0 = (float) v.xForTime (n.start), x1 = (float) v.xForTime (n.end), yc = (float) v.yForPitch (activePitches[(std::size_t) best]);
    const float w = x1 - x0;
    const float edge = w >= 14.0f ? juce::jlimit (4.0f, 10.0f, w * 0.22f) : w >= 8.0f ? 2.5f : 0.0f;
    h.index = best;
    h.id = n.id;
    h.zone = Zone::Body;

    switch (tool)
    {
        case Tool::Main:
            if (p.y < yc - band * 0.3f) h.zone = Zone::Top;
            else if (p.x < x0 + edge) h.zone = Zone::StartEdge;
            else if (p.x > x1 - edge) h.zone = Zone::EndEdge;
            break;
        case Tool::Timing:
            if (p.x < x0 + edge) h.zone = Zone::StartEdge;
            else if (p.x > x1 - edge) h.zone = Zone::EndEdge;
            break;
        case Tool::Fade:
            h.zone = p.x < (x0 + x1) * 0.5f ? Zone::StartEdge : Zone::EndEdge;
            break;
        case Tool::TimeHandle:
            for (std::size_t k = 0; k < n.timeHandles.size(); ++k)
                if (std::abs (p.x - (float) v.xForTime (n.timeHandles[k].dstTime)) <= 5.0f)
                {
                    h.zone = Zone::Handle;
                    h.handle = (int) k;
                    break;
                }
            break;
        case Tool::Pitch: case Tool::PitchModulation: case Tool::PitchDrift: case Tool::Formant: case Tool::Amplitude:
        case Tool::AttackSpeed: case Tool::Separation: case Tool::Scroll: case Tool::Zoom:
            break;
    }
    return h;
}

juce::MouseCursor NoteCanvas::cursorFor (const Hit& h) const
{
    using C = juce::MouseCursor;
    const auto tool = ctx.view.tool;
    if (tool == Tool::Scroll) return C::DraggingHandCursor;
    if (tool == Tool::Zoom) return C::CrosshairCursor;
    if (h.id == 0) return C::NormalCursor;
    switch (h.zone)
    {
        case Zone::Separation: return C::LeftRightResizeCursor;
        case Zone::Handle: return C::LeftRightResizeCursor;
        case Zone::StartEdge: return tool == Tool::Fade ? C::LeftRightResizeCursor : C::LeftEdgeResizeCursor;
        case Zone::EndEdge: return tool == Tool::Fade ? C::LeftRightResizeCursor : C::RightEdgeResizeCursor;
        case Zone::Top: return C::IBeamCursor;
        case Zone::Body:
        case Zone::None: break;
    }
    switch (tool)
    {
        case Tool::Main: return C::UpDownLeftRightResizeCursor;
        case Tool::Timing: return C::LeftRightResizeCursor;
        case Tool::TimeHandle: return C::CrosshairCursor;
        case Tool::Separation: return C::IBeamCursor;
        case Tool::Pitch: case Tool::PitchModulation: case Tool::PitchDrift: case Tool::Formant: case Tool::Amplitude: case Tool::AttackSpeed:
            return C::UpDownResizeCursor;
        case Tool::Fade: case Tool::Scroll: case Tool::Zoom: break;
    }
    return C::NormalCursor;
}

void NoteCanvas::updateHover (juce::Point<float> p, const juce::ModifierKeys&)
{
    const auto now = hitTest (p);
    if (! (now == hover))
    {
        const auto old = hover;
        hover = now;
        const auto refresh = [this] (const Hit& h)
        {
            if (h.id == 0) return;
            repaintNote (h.id);
            if (h.sepRight != 0) repaintNote (h.sepRight);
        };
        refresh (old);
        refresh (now);
    }
    setMouseCursor (cursorFor (now));
}

void NoteCanvas::mouseMove (const juce::MouseEvent& e) { updateHover (e.position, e.mods); }

void NoteCanvas::mouseExit (const juce::MouseEvent&)
{
    if (hover.id == 0) return;
    const auto old = hover;
    hover = Hit();
    repaintNote (old.id);
    if (old.sepRight != 0) repaintNote (old.sepRight);
}

void NoteCanvas::modifierKeysChanged (const juce::ModifierKeys& mods)
{
    // the fine / snapped state may change while the pointer rests
    if (drag.kind != DragKind::None && drag.kind != DragKind::Pending && ! drag.cancelled) continueDrag (drag.lastPos, mods);
}

// ---- mouse -----------------------------------------------------------------------------------------------

void NoteCanvas::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    if (drag.gesture && ctx.session.isGestureActive()) ctx.session.endGesture();
    drag = Drag();
    const auto hit = hitTest (e.position);
    auto& v = ctx.view;

    if (e.mods.isPopupMenu())
    {
        if (hit.id != 0 && hit.zone != Zone::Separation && ! ctx.session.isSelected (hit.id)) ctx.session.selectNote (hit.id, false);
        showContextMenu (hit);
        return;
    }

    drag.pressPos = drag.lastPos = e.position;
    drag.mods = e.mods;
    drag.pressTime = v.timeForX (e.position.x);
    drag.pressPitch = v.pitchForY (e.position.y);
    drag.viewStart = v.viewStart;
    drag.viewTop = v.viewTopPitch;
    drag.track = ctx.session.activeTrackId();

    if (v.tool == Tool::Scroll || e.mods.isMiddleButtonDown())
    {
        drag.kind = DragKind::Scroll;
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        return;
    }
    if (v.tool == Tool::Zoom) { drag.kind = DragKind::Zoom; return; }

    const auto* track = ctx.activeTrack();
    if (track == nullptr || track->notes.empty())
    {
        if ((track == nullptr || track->audio == nullptr) && ctx.engine.jobs().empty()) ctx.commands.perform (Command::ImportAudio);
        return;
    }
    if (e.getNumberOfClicks() > 1) return; // mouseDoubleClick takes it from here

    if (hit.id == 0)
    {
        drag.kind = DragKind::Pending;
        drag.intended = DragKind::RubberBand;
        if (e.mods.isShiftDown() || e.mods.isCommandDown() || e.mods.isCtrlDown()) drag.baseSelection = ctx.session.selection();
        return;
    }
    beginNoteDrag (e, hit);
}

void NoteCanvas::beginNoteDrag (const juce::MouseEvent& e, const Hit& hit)
{
    const auto* track = ctx.activeTrack();
    const auto tool = ctx.view.tool;
    drag.hit = hit;

    if (hit.zone == Zone::Separation)
    {
        if (const auto* left = track->findNote (hit.sepLeft)) drag.edgeTime = left->end;
        drag.kind = DragKind::Pending;
        drag.intended = DragKind::Separation;
        return;
    }

    // selection
    if (e.mods.isShiftDown()) ctx.session.selectNote (hit.id, true);
    else if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        ctx.session.toggleNoteSelected (hit.id);
        if (! ctx.session.isSelected (hit.id)) return;
    }
    else if (! ctx.session.isSelected (hit.id)) ctx.session.selectNote (hit.id, false);
    else drag.collapseOnClick = ctx.session.selection().size() > 1;

    focusNote = hit.id;
    drag.notes = ctx.selectedNotes();
    const auto* note = track->findNote (hit.id);
    if (note == nullptr) return;
    drag.anchorStart = note->start;
    drag.anchorEnd = note->end;
    drag.lastSemitone = juce::roundToInt (note->pitch());
    const bool pitched = note->kind == NoteKind::Pitched;

    drag.kind = DragKind::Pending;
    switch (tool)
    {
        case Tool::Main:
            drag.intended = hit.zone == Zone::StartEdge ? DragKind::StretchStart : hit.zone == Zone::EndEdge ? DragKind::StretchEnd
                          : pitched ? DragKind::MoveUndecided : DragKind::MoveTime;
            break;
        case Tool::Pitch: drag.intended = DragKind::MovePitch; break;
        case Tool::PitchModulation: drag.intended = DragKind::PitchModulation; break;
        case Tool::PitchDrift: drag.intended = DragKind::PitchDrift; break;
        case Tool::Formant: drag.intended = DragKind::Formant; break;
        case Tool::Amplitude: drag.intended = DragKind::Amplitude; break;
        case Tool::Fade: drag.intended = hit.zone == Zone::StartEdge ? DragKind::FadeIn : DragKind::FadeOut; break;
        case Tool::Timing:
            drag.intended = hit.zone == Zone::StartEdge ? DragKind::StretchStart : hit.zone == Zone::EndEdge ? DragKind::StretchEnd : DragKind::MoveTime;
            break;
        case Tool::TimeHandle:
            drag.intended = DragKind::TimeHandle;
            if (hit.zone == Zone::Handle) drag.edgeTime = note->timeHandles[(std::size_t) hit.handle].dstTime;
            else
            {
                // the press itself creates the handle; dragging on moves it
                drag.addHandle = true;
                drag.edgeTime = drag.pressTime;
                drag.kind = DragKind::TimeHandle;
                startGesture ("Add Time Handle");
                applyEdit (e.position, e.mods);
            }
            break;
        case Tool::AttackSpeed: drag.intended = DragKind::AttackSpeed; break;
        case Tool::Separation: drag.intended = DragKind::None; break; // notes are split by double-click
        case Tool::Scroll: case Tool::Zoom: break;
    }
    if (drag.intended == DragKind::StretchStart) drag.edgeTime = note->start;
    if (drag.intended == DragKind::StretchEnd) drag.edgeTime = note->end;

    audition (hit.id);
}

void NoteCanvas::startGesture (const juce::String& name)
{
    ctx.session.beginGesture (name);
    drag.gesture = true;
    startTimerHz (30);
}

void NoteCanvas::mouseDrag (const juce::MouseEvent& e)
{
    if (drag.kind == DragKind::None || drag.cancelled) return;
    continueDrag (e.position, e.mods);
}

void NoteCanvas::continueDrag (juce::Point<float> pos, const juce::ModifierKeys& mods)
{
    auto& v = ctx.view;
    const auto previous = drag.lastPos;
    drag.lastPos = pos;
    drag.mods = mods;

    if (drag.kind == DragKind::Pending)
    {
        if (pos.getDistanceFrom (drag.pressPos) < kDragThreshold || drag.intended == DragKind::None) return;
        drag.kind = drag.intended;
        if (drag.kind == DragKind::MoveUndecided)
            drag.kind = std::abs (pos.y - drag.pressPos.y) > std::abs (pos.x - drag.pressPos.x) ? DragKind::MovePitch : DragKind::MoveTime;
        switch (drag.kind)
        {
            case DragKind::RubberBand: startTimerHz (30); break;
            case DragKind::MovePitch: startGesture ("Move Pitch"); break;
            case DragKind::MoveTime: startGesture ("Move Notes"); break;
            case DragKind::StretchStart: case DragKind::StretchEnd: startGesture ("Stretch Notes"); break;
            case DragKind::Separation: startGesture ("Move Note Separation"); break;
            case DragKind::PitchModulation: startGesture ("Pitch Modulation"); break;
            case DragKind::PitchDrift: startGesture ("Pitch Drift"); break;
            case DragKind::Formant: startGesture ("Shift Formants"); break;
            case DragKind::Amplitude: startGesture ("Change Level"); break;
            case DragKind::FadeIn: startGesture ("Fade In"); break;
            case DragKind::FadeOut: startGesture ("Fade Out"); break;
            case DragKind::TimeHandle: startGesture ("Move Time Handle"); break;
            case DragKind::AttackSpeed: startGesture ("Attack Speed"); break;
            case DragKind::None: case DragKind::Pending: case DragKind::MoveUndecided: case DragKind::Scroll: case DragKind::Zoom: break;
        }
        hover = Hit();
    }

    switch (drag.kind)
    {
        case DragKind::Scroll:
            v.viewStart = drag.viewStart - double (pos.x - drag.pressPos.x) / v.pixelsPerSecond;
            v.viewTopPitch = drag.viewTop + double (pos.y - drag.pressPos.y) / v.pixelsPerSemitone;
            constrainView (ctx, getWidth(), getHeight());
            v.changed();
            break;
        case DragKind::Zoom:
        {
            const double t = v.timeForX (drag.pressPos.x), p = v.pitchForY (drag.pressPos.y);
            v.pixelsPerSecond = juce::jlimit (4.0, 4000.0, v.pixelsPerSecond * std::exp (double (pos.x - previous.x) * 0.012));
            v.pixelsPerSemitone = juce::jlimit (6.0, 120.0, v.pixelsPerSemitone * std::exp (double (previous.y - pos.y) * 0.012));
            v.viewStart = t - double (drag.pressPos.x) / v.pixelsPerSecond;
            v.viewTopPitch = p + double (drag.pressPos.y) / v.pixelsPerSemitone;
            constrainView (ctx, getWidth(), getHeight());
            v.changed();
            break;
        }
        case DragKind::RubberBand: updateRubberBand (pos); break;
        case DragKind::None: case DragKind::Pending: case DragKind::MoveUndecided: break;
        case DragKind::MovePitch: case DragKind::MoveTime: case DragKind::StretchStart: case DragKind::StretchEnd: case DragKind::Separation:
        case DragKind::PitchModulation: case DragKind::PitchDrift: case DragKind::Formant: case DragKind::Amplitude: case DragKind::FadeIn:
        case DragKind::FadeOut: case DragKind::TimeHandle: case DragKind::AttackSpeed:
            applyEdit (pos, mods);
            break;
    }
}

void NoteCanvas::updateRubberBand (juce::Point<float> pos)
{
    const auto& v = ctx.view;
    const auto* track = ctx.activeTrack();
    if (track == nullptr) return;
    // the press point is kept in model coordinates, so the band stays put when the view scrolls under it
    const juce::Point<float> anchor ((float) v.xForTime (drag.pressTime), (float) v.yForPitch (drag.pressPitch));
    const auto old = rubberBand;
    rubberBand = juce::Rectangle<float> (anchor, pos);
    repaint (old.getUnion (rubberBand).expanded (2.0f).getSmallestIntegerContainer());

    const double t0 = v.timeForX (rubberBand.getX()), t1 = v.timeForX (rubberBand.getRight());
    const double high = v.pitchForY (rubberBand.getY()) + 0.35, low = v.pitchForY (rubberBand.getBottom()) - 0.35;
    auto selection = drag.baseSelection;
    const auto [first, last] = visibleNotes (*track, t0, t1);
    for (int i = first; i < last; ++i)
    {
        const double p = displayPitchOf (i);
        if (p >= low && p <= high) selection.insert (track->notes[(std::size_t) i].id);
    }
    if (selection != ctx.session.selection()) ctx.session.setSelection (std::move (selection));
}

void NoteCanvas::applyEdit (juce::Point<float> pos, const juce::ModifierKeys& mods)
{
    if (! ctx.session.isGestureActive()) { drag.cancelled = true; return; }
    const auto& v = ctx.view;
    const bool fine = fineModifier (mods);
    const double dt = v.timeForX (pos.x) - drag.pressTime;
    const double dPitch = v.pitchForY (pos.y) - drag.pressPitch;
    const double up = double (drag.pressPos.y - pos.y); // pixels, for the tools that are not tied to the axes
    const auto trackId = drag.track;
    const auto ids = drag.notes;
    const auto anchor = drag.hit.id;
    const auto kind = drag.kind;
    const auto grid = snapGrid (ctx);
    const bool snapT = timeSnapActive (ctx, mods);
    const auto snapP = fine ? edit::PitchSnap::Off : pitchSnapMode (ctx);
    const double pointerTime = v.timeForX (pos.x);

    // which end of a multi-selection is being stretched
    bool stretchSelection = false;
    if ((kind == DragKind::StretchStart || kind == DragKind::StretchEnd) && ids.size() > 1)
        if (const auto* track = ctx.activeTrack())
        {
            const auto sorted = edit::sortedByTime (*track, ids);
            stretchSelection = ! sorted.empty() && (kind == DragKind::StretchStart ? sorted.front() == anchor : sorted.back() == anchor);
        }

    const double edgeTarget = drag.edgeTime + dt;
    const auto sepLeft = drag.hit.sepLeft;
    const int handle = drag.hit.handle;
    const bool addHandle = drag.addHandle;
    const double handleOrigin = drag.edgeTime;
    const bool moved = pos.getDistanceFrom (drag.pressPos) >= kDragThreshold;
    const double anchorStart = drag.anchorStart, anchorEnd = drag.anchorEnd;

    ctx.session.updateGesture ([=] (Document& doc)
    {
        auto* track = doc.findTrack (trackId);
        if (track == nullptr) return RenderRanges();
        const auto snapped = [&] (double t) { return snapT ? edit::snapTimeToGrid (doc.tempo, t, grid) : t; };
        switch (kind)
        {
            case DragKind::MovePitch:
            {
                edit::PitchMove move;
                move.snap = snapP;
                move.anchor = anchor;
                edit::movePitch (doc, *track, ids, dPitch, move);
                break;
            }
            case DragKind::MoveTime:
            {
                edit::TimeMove move;
                move.snap = snapT ? edit::TimeSnap::Relative : edit::TimeSnap::Off;
                move.grid = grid;
                move.anchor = anchor;
                edit::moveNotes (doc.tempo, *track, ids, dt, move);
                break;
            }
            case DragKind::StretchStart:
            case DragKind::StretchEnd:
            {
                const auto edge = kind == DragKind::StretchStart ? edit::NoteEdge::Start : edit::NoteEdge::End;
                if (stretchSelection) edit::stretchNotes (*track, ids, edge, snapped (edgeTarget));
                else edit::moveNoteEdge (*track, anchor, edge, snapped (edgeTarget));
                break;
            }
            case DragKind::Separation: edit::moveSeparation (*track, sepLeft, snapped (edgeTarget)); break;
            case DragKind::PitchModulation: edit::adjustPitchModulation (*track, ids, float (up * (fine ? 0.002 : 0.01))); break;
            case DragKind::PitchDrift: edit::adjustPitchDrift (*track, ids, float (up * (fine ? 0.002 : 0.01))); break;
            case DragKind::Formant: edit::adjustFormantShift (*track, ids, float (fine ? dPitch : std::round (dPitch * 10.0) / 10.0)); break;
            case DragKind::Amplitude: edit::adjustGain (*track, ids, float (fine ? up * 0.02 : std::round (up * 0.12 * 2.0) / 2.0)); break;
            case DragKind::AttackSpeed: edit::adjustAttackSpeed (*track, ids, float (up * (fine ? 0.002 : 0.01))); break;
            case DragKind::FadeIn: edit::setFadeIn (*track, ids, float (std::max (0.0, pointerTime - anchorStart))); break;
            case DragKind::FadeOut: edit::setFadeOut (*track, ids, float (std::max (0.0, anchorEnd - pointerTime))); break;
            case DragKind::TimeHandle:
            {
                int index = handle;
                if (addHandle) index = edit::addTimeHandle (*track, anchor, handleOrigin).index;
                if (index >= 0 && moved) edit::moveTimeHandle (*track, anchor, index, snapped (handleOrigin + dt));
                break;
            }
            case DragKind::None: case DragKind::Pending: case DragKind::RubberBand: case DragKind::MoveUndecided: case DragKind::Scroll: case DragKind::Zoom:
                break;
        }
        return RenderRanges();
    });

    // the value being changed, read back from the document (the edit layer clamps)
    const auto* track = ctx.activeTrack();
    const auto* note = track != nullptr ? track->findNote (kind == DragKind::Separation ? sepLeft : anchor) : nullptr;
    if (note == nullptr) return;
    juce::String text;
    switch (kind)
    {
        case DragKind::MovePitch:
        {
            text = pitchReadout (ctx.session.document(), note->pitch());
            const int semitone = juce::roundToInt (note->pitch());
            if (semitone != drag.lastSemitone)
            {
                drag.lastSemitone = semitone;
                audition (anchor);
            }
            break;
        }
        case DragKind::MoveTime:
            text = signedText ((note->start - anchorStart) * 1000.0, 0, "ms") + "   " + juce::String (edit::formatBarBeat (ctx.session.document().tempo, note->start));
            break;
        case DragKind::StretchStart:
        case DragKind::StretchEnd:
            text = juce::String (100.0 * note->duration() / std::max (1.0e-6, anchorEnd - anchorStart), 1) + " %";
            break;
        case DragKind::Separation: text = signedText ((note->end - drag.edgeTime) * 1000.0, 0, "ms"); break;
        case DragKind::PitchModulation: text = juce::String (juce::roundToInt (double (note->pitchModulation) * 100.0)) + " %"; break;
        case DragKind::PitchDrift: text = juce::String (juce::roundToInt (double (note->pitchDrift) * 100.0)) + " %"; break;
        case DragKind::Formant: text = signedText (double (note->formantShift), 2, "st"); break;
        case DragKind::Amplitude: text = signedText (double (note->gainDb), 1, "dB"); break;
        case DragKind::AttackSpeed: text = signedText (double (note->attackSpeed) * 100.0, 0, "%"); break;
        case DragKind::FadeIn: text = juce::String (juce::roundToInt (double (note->fadeIn) * 1000.0)) + " ms"; break;
        case DragKind::FadeOut: text = juce::String (juce::roundToInt (double (note->fadeOut) * 1000.0)) + " ms"; break;
        case DragKind::TimeHandle:
        {
            const int index = addHandle ? edit::timeHandleAt (*note, handleOrigin + (moved ? dt : 0.0), 1.0e9) : handle;
            if (index >= 0 && index < (int) note->timeHandles.size())
                text = signedText ((note->timeHandles[(std::size_t) index].dstTime - handleOrigin) * 1000.0, 0, "ms");
            break;
        }
        case DragKind::None: case DragKind::Pending: case DragKind::RubberBand: case DragKind::MoveUndecided: case DragKind::Scroll: case DragKind::Zoom:
            break;
    }
    setReadout (text, pos);
}

void NoteCanvas::setReadout (const juce::String& text, juce::Point<float> near)
{
    const auto old = readoutBounds;
    readout = text;
    if (text.isEmpty()) readoutBounds = {};
    else
    {
        const int w = juce::GlyphArrangement::getStringWidthInt (theme::font (12.5f, true), text) + 22;
        auto r = juce::Rectangle<int> (juce::roundToInt (near.x) + 16, juce::roundToInt (near.y) - 34, w, 24);
        if (r.getRight() > getWidth() - 4) r.setX (juce::roundToInt (near.x) - 16 - w);
        if (r.getY() < 4) r.setY (juce::roundToInt (near.y) + 18);
        readoutBounds = r.constrainedWithin (getLocalBounds());
    }
    if (! old.isEmpty()) repaint (old);
    if (! readoutBounds.isEmpty()) repaint (readoutBounds);
}

void NoteCanvas::finishDrag (bool cancel)
{
    stopTimer();
    if (drag.gesture && ctx.session.isGestureActive())
    {
        if (cancel) ctx.session.cancelGesture();
        else ctx.session.endGesture();
    }
    drag.gesture = false;

    if (! cancel && drag.kind == DragKind::Pending)
    {
        // a click
        if (drag.intended == DragKind::RubberBand)
        {
            if (drag.baseSelection.empty() && ! drag.mods.isShiftDown() && ! drag.mods.isCommandDown() && ! drag.mods.isCtrlDown()) ctx.session.clearSelection();
        }
        else if (drag.collapseOnClick && drag.hit.id != 0) ctx.session.selectNote (drag.hit.id, false);
    }
    if (cancel && drag.kind == DragKind::RubberBand) ctx.session.setSelection (drag.baseSelection);

    if (! rubberBand.isEmpty())
    {
        repaint (rubberBand.expanded (2.0f).getSmallestIntegerContainer());
        rubberBand = {};
    }
    setReadout ({}, {});
    const bool wasSeparation = drag.kind == DragKind::Separation;
    drag.kind = DragKind::None;
    drag.cancelled = cancel;
    if (wasSeparation) repaint();
}

void NoteCanvas::mouseUp (const juce::MouseEvent& e)
{
    if (drag.kind != DragKind::None) finishDrag (false);
    drag = Drag();
    updateHover (e.position, e.mods);
}

void NoteCanvas::timerCallback()
{
    // auto-scroll while a drag is held at (or beyond) the edge of the canvas
    if (drag.kind == DragKind::None || drag.kind == DragKind::Pending || drag.cancelled) { stopTimer(); return; }
    const bool horizontal = drag.kind == DragKind::RubberBand || drag.kind == DragKind::MoveTime || drag.kind == DragKind::StretchStart
                            || drag.kind == DragKind::StretchEnd || drag.kind == DragKind::Separation || drag.kind == DragKind::TimeHandle
                            || drag.kind == DragKind::FadeIn || drag.kind == DragKind::FadeOut;
    const bool vertical = drag.kind == DragKind::RubberBand || drag.kind == DragKind::MovePitch;
    const auto speed = [] (float pos, float size)
    {
        const float zone = 14.0f;
        if (pos < zone) return -std::min (36.0f, (zone - pos) * 0.6f + 2.0f);
        if (pos > size - zone) return std::min (36.0f, (pos - (size - zone)) * 0.6f + 2.0f);
        return 0.0f;
    };
    const float sx = horizontal ? speed (drag.lastPos.x, (float) getWidth()) : 0.0f;
    const float sy = vertical ? speed (drag.lastPos.y, (float) getHeight()) : 0.0f;
    if (sx == 0.0f && sy == 0.0f) return;

    auto& v = ctx.view;
    const double start = v.viewStart, top = v.viewTopPitch;
    v.viewStart += double (sx) / v.pixelsPerSecond;
    v.viewTopPitch -= double (sy) / v.pixelsPerSemitone;
    constrainView (ctx, getWidth(), getHeight());
    if (v.viewStart == start && v.viewTopPitch == top) return;
    v.changed();
    continueDrag (drag.lastPos, drag.mods);
}

void NoteCanvas::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    wheelNavigate (ctx, e.position, e.mods, wheel, getLocalBounds());
    if (drag.kind != DragKind::None && drag.kind != DragKind::Pending && ! drag.cancelled) continueDrag (e.position, e.mods);
}

void NoteCanvas::mouseMagnify (const juce::MouseEvent& e, float scaleFactor)
{
    auto& v = ctx.view;
    const double t = v.timeForX (e.position.x);
    v.pixelsPerSecond = juce::jlimit (4.0, 4000.0, v.pixelsPerSecond * double (scaleFactor));
    v.viewStart = t - double (e.position.x) / v.pixelsPerSecond;
    constrainView (ctx, getWidth(), getHeight());
    v.changed();
}

// ---- double click ----------------------------------------------------------------------------------------

void NoteCanvas::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) return;
    if (ctx.view.tool == Tool::Zoom) { ctx.commands.perform (Command::ZoomToFit); return; }
    const auto hit = hitTest (e.position);
    if (hit.id != 0) doubleClickNote (hit, e.position, e.mods);
}

void NoteCanvas::doubleClickNote (const Hit& hit, juce::Point<float> pos, const juce::ModifierKeys&)
{
    const auto trackId = ctx.session.activeTrackId();
    const auto tool = ctx.view.tool;
    const double time = ctx.view.timeForX (pos.x);
    const auto id = hit.id;
    auto ids = ctx.selectedNotes();
    if (std::find (ids.begin(), ids.end(), id) == ids.end()) ids = { id };

    const auto onTrack = [&] (const juce::String& name, std::function<void (Document&, Track&)> fn)
    {
        ctx.session.perform (name, [trackId, fn] (Document& doc)
        {
            if (auto* t = doc.findTrack (trackId)) fn (doc, *t);
            return RenderRanges();
        });
    };
    const auto split = [&] { onTrack ("Split Note", [=] (Document& doc, Track&) { edit::splitNote (doc, trackId, id, time); }); };
    const auto snapPitch = [&]
    {
        auto mode = pitchSnapMode (ctx);
        if (mode == edit::PitchSnap::Off) mode = edit::PitchSnap::Semitone;
        onTrack ("Snap Pitch", [=] (Document& doc, Track& t)
        {
            edit::PitchMove move;
            move.snap = mode;
            move.snapEachNote = true;
            edit::movePitch (doc, t, ids, 0.0, move);
        });
        audition (id);
    };
    const auto reset = [&] (const juce::String& name, unsigned what)
    {
        onTrack (name, [=] (Document&, Track& t) { edit::resetEdits (t, ids, what); });
    };

    switch (tool)
    {
        case Tool::Main:
            if (hit.zone == Zone::Top) split();
            else if (hit.zone == Zone::Body) snapPitch();
            break;
        case Tool::Pitch: snapPitch(); break;
        case Tool::PitchModulation: reset ("Reset Pitch Modulation", edit::Reset::PitchModulation); break;
        case Tool::PitchDrift: reset ("Reset Pitch Drift", edit::Reset::PitchDrift); break;
        case Tool::Formant: reset ("Reset Formants", edit::Reset::Formants); break;
        case Tool::Amplitude: onTrack ("Mute Notes", [=] (Document&, Track& t) { edit::toggleMuted (t, ids); }); break;
        case Tool::Fade: reset ("Reset Fades", edit::Reset::Fades); break;
        case Tool::AttackSpeed: reset ("Reset Attack Speed", edit::Reset::AttackSpeed); break;
        case Tool::TimeHandle:
            if (hit.zone == Zone::Handle)
            {
                const int handle = hit.handle;
                onTrack ("Remove Time Handle", [=] (Document&, Track& t) { edit::removeTimeHandle (t, id, handle); });
            }
            break;
        case Tool::Separation:
            if (hit.zone == Zone::Separation)
            {
                const edit::NoteIds pair { hit.sepLeft, hit.sepRight };
                onTrack ("Merge Notes", [=] (Document&, Track& t) { edit::mergeNotes (t, pair); });
            }
            else split();
            break;
        case Tool::Timing: case Tool::Scroll: case Tool::Zoom: break;
    }
    hover = hitTest (pos);
    repaint();
}

// ---- keyboard --------------------------------------------------------------------------------------------

void NoteCanvas::audition (NoteId id)
{
    if (! ctx.view.auditionOnEdit || id == 0 || ctx.engine.isRunning()) return;
    if (ctx.engine.pendingRenderWork() > 0) { pendingAudition = id; return; }
    pendingAudition = 0;
    ctx.engine.auditionNote (ctx.session.activeTrackId(), id);
}

void NoteCanvas::nudge (int steps, bool octave)
{
    const auto command = octave ? (steps > 0 ? Command::NudgeOctaveUp : Command::NudgeOctaveDown) : (steps > 0 ? Command::NudgePitchUp : Command::NudgePitchDown);
    if (ctx.commands.has (command)) ctx.commands.perform (command);
    else
    {
        // nobody owns the command (the editor is hosted without the shell): do it here
        const auto ids = ctx.selectedNotes();
        const auto trackId = ctx.session.activeTrackId();
        const auto mode = pitchSnapMode (ctx);
        if (ids.empty()) return;
        ctx.session.perform ("Nudge Pitch", [=] (Document& doc)
        {
            if (auto* t = doc.findTrack (trackId))
            {
                if (octave) edit::movePitch (doc, *t, ids, 12.0 * steps);
                else edit::nudgePitch (doc, *t, ids, steps, mode);
            }
            return RenderRanges();
        });
    }
    const auto& selection = ctx.session.selection();
    if (! selection.empty()) audition (selection.count (focusNote) != 0 ? focusNote : *selection.begin());
}

void NoteCanvas::stepSelection (int direction)
{
    const auto* track = ctx.activeTrack();
    if (track == nullptr || track->notes.empty()) return;
    const auto sorted = edit::sortedByTime (*track, ctx.selectedNotes());
    NoteId next = 0;
    if (sorted.empty())
    {
        // start from the playhead, or from the first visible note
        next = edit::firstNoteFrom (*track, std::max (ctx.view.viewStart, 0.0));
        if (next == 0) next = track->notes.front().id;
    }
    else
    {
        const NoteId from = std::find (sorted.begin(), sorted.end(), focusNote) != sorted.end() ? focusNote : (direction > 0 ? sorted.back() : sorted.front());
        next = direction > 0 ? edit::nextNote (*track, from) : edit::previousNote (*track, from);
        if (next == 0) next = from;
    }
    focusNote = next;
    ctx.session.selectNote (next, false);
    for (std::size_t i = 0; i < track->notes.size(); ++i)
        if (track->notes[i].id == next)
        {
            reveal (track->notes[i].start, track->notes[i].end, displayPitchOf ((int) i));
            break;
        }
    audition (next);
}

bool NoteCanvas::keyPressed (const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();
    if (key.getKeyCode() == juce::KeyPress::escapeKey)
    {
        if (drag.kind != DragKind::None) { finishDrag (true); return true; }
        if (! ctx.session.selection().empty()) { ctx.session.clearSelection(); return true; }
        return false;
    }
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown()) return false; // shortcuts belong to the shell
    if (drag.kind != DragKind::None && drag.kind != DragKind::Pending) return false;

    const int code = key.getKeyCode();
    if (code == juce::KeyPress::upKey) { nudge (1, mods.isShiftDown()); return true; }
    if (code == juce::KeyPress::downKey) { nudge (-1, mods.isShiftDown()); return true; }
    if (code == juce::KeyPress::leftKey) { stepSelection (-1); return true; }
    if (code == juce::KeyPress::rightKey) { stepSelection (1); return true; }
    if (code == juce::KeyPress::tabKey) { stepSelection (mods.isShiftDown() ? -1 : 1); return true; }
    return false;
}

// ---- context menu ----------------------------------------------------------------------------------------

void NoteCanvas::showContextMenu (const Hit& hit)
{
    juce::PopupMenu menu;
    const auto add = [this] (juce::PopupMenu& m, std::initializer_list<MenuEntry> entries)
    {
        int added = 0;
        for (const auto& e : entries)
        {
            if (! ctx.commands.has (e.command)) continue;
            m.addItem (kCommandBase + int (e.command), e.name, ctx.commands.isEnabled (e.command), ctx.commands.isTicked (e.command));
            ++added;
        }
        return added;
    };

    if (add (menu, { { Command::Cut, "Cut" }, { Command::Copy, "Copy" }, { Command::Paste, "Paste" }, { Command::Delete, "Delete" } }) > 0) menu.addSeparator();

    int selectItems = add (menu, { { Command::SelectAll, "Select All" } });
    juce::PopupMenu special;
    if (add (special, { { Command::SelectSamePitch, "Same Pitch" }, { Command::SelectSamePitchClass, "Same Pitch in All Octaves" },
                        { Command::SelectEdited, "Edited Notes" }, { Command::InvertSelection, "Invert Selection" }, { Command::DeselectAll, "Deselect All" } }) > 0)
    {
        menu.addSubMenu ("Select Special", special);
        ++selectItems;
    }
    if (selectItems > 0) menu.addSeparator();

    int noteItems = 0;
    const bool onNote = hit.id != 0 && hit.zone != Zone::Separation;
    if (onNote)
    {
        menu.addItem (kSplitHere, "Split Here");
        menu.addItem (kSnapPitch, "Snap Pitch to Grid");
        noteItems += 2;
    }
    noteItems += add (menu, { { Command::SplitAtPlayhead, "Split at Playhead" }, { Command::MergeNotes, "Merge Notes" }, { Command::ToggleMute, "Mute / Unmute" } });
    juce::PopupMenu reset;
    if (add (reset, { { Command::ResetPitchCenter, "Pitch" }, { Command::ResetPitchModulation, "Pitch Modulation" }, { Command::ResetPitchDrift, "Pitch Drift" },
                      { Command::ResetFormants, "Formants" }, { Command::ResetAmplitude, "Level" }, { Command::ResetFades, "Fades" },
                      { Command::ResetTiming, "Timing" }, { Command::ResetTimeHandles, "Time Handles" }, { Command::ResetAttackSpeed, "Attack Speed" } }) > 0)
    {
        if (ctx.commands.has (Command::ResetAll))
        {
            reset.addSeparator();
            add (reset, { { Command::ResetAll, "All Edits" } });
        }
        menu.addSubMenu ("Reset", reset);
        ++noteItems;
    }
    else noteItems += add (menu, { { Command::ResetAll, "Reset All Edits" } });
    if (noteItems > 0) menu.addSeparator();

    if (add (menu, { { Command::ZoomToSelection, "Zoom to Selection" }, { Command::ZoomToFit, "Zoom to Fit" } }) > 0) menu.addSeparator();

    juce::PopupMenu tools;
    for (const auto t : { Tool::Main, Tool::Pitch, Tool::PitchModulation, Tool::PitchDrift, Tool::Formant, Tool::Amplitude, Tool::Fade, Tool::Timing,
                          Tool::TimeHandle, Tool::AttackSpeed, Tool::Separation, Tool::Scroll, Tool::Zoom })
    {
        if (t == Tool::Scroll) tools.addSeparator();
        tools.addItem (kToolBase + int (t), toolName (t), true, ctx.view.tool == t);
    }
    menu.addSubMenu ("Tool", tools);

    const auto pos = getMouseXYRelative().toFloat();
    juce::Component::SafePointer<NoteCanvas> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withParentComponent (nullptr), [safe, hit, pos] (int result)
    {
        if (safe == nullptr || result == 0) return;
        auto& self = *safe;
        if (result >= kSplitHere)
        {
            // reuse the double-click actions of the tools that own them
            const auto tool = self.ctx.view.tool;
            self.ctx.view.tool = result == kSplitHere ? Tool::Separation : Tool::Pitch;
            auto h = hit;
            h.zone = Zone::Body;
            self.doubleClickNote (h, pos, {});
            self.ctx.view.tool = tool;
            self.hover = self.hitTest (self.getMouseXYRelative().toFloat());
        }
        else if (result >= kToolBase) self.ctx.view.setTool (Tool (result - kToolBase));
        else if (result >= kCommandBase) self.ctx.commands.perform (Command (result - kCommandBase));
    });
}
} // namespace vm::ui::noteeditor
