// NoteCanvas: drawing. Everything is drawn from the model for the clip region only; per-note envelopes and
// pitch curves come from the geometry cache, so a paint costs a few points per visible pixel column.
#include "UI/NoteEditor/NoteCanvas.h"

namespace vm::ui::noteeditor
{
namespace
{
    constexpr double kTransitionGap = 0.15; // seconds: consecutive notes closer than this get a pitch transition

    bool pitchEdited (const Note& n) { return n.pitchShift != 0.0f || n.pitchModulation != 1.0f || n.pitchDrift != 1.0f; }
}

float NoteCanvas::bandHalfHeight() const { return (float) std::max (0.5 * ctx.view.pixelsPerSemitone, 9.0); }

const Note* NoteCanvas::noteAt (int index) const
{
    const auto* t = ctx.activeTrack();
    return t != nullptr && index >= 0 && index < (int) t->notes.size() ? &t->notes[(std::size_t) index] : nullptr;
}

float NoteCanvas::displayPitchOf (int index) const
{
    return index >= 0 && index < (int) activePitches.size() ? activePitches[(std::size_t) index] : 60.0f;
}

std::pair<int, int> NoteCanvas::visibleNotes (const Track& t, double startSeconds, double endSeconds) const
{
    const auto first = std::lower_bound (t.notes.begin(), t.notes.end(), startSeconds, [] (const Note& n, double s) { return n.end <= s; });
    const auto last = std::lower_bound (first, t.notes.end(), endSeconds, [] (const Note& n, double s) { return n.start < s; });
    return { int (first - t.notes.begin()), int (last - t.notes.begin()) };
}

juce::Rectangle<int> NoteCanvas::noteBounds (const Note& n, float displayPitch) const
{
    const auto& v = ctx.view;
    const double x0 = v.xForTime (n.start), x1 = v.xForTime (n.end), yc = v.yForPitch (displayPitch);
    const double half = 0.75 * v.pixelsPerSemitone + 10.0;
    return juce::Rectangle<double> (x0 - 4.0, yc - half, x1 - x0 + 8.0, half * 2.0).getSmallestIntegerContainer();
}

void NoteCanvas::repaintTimeRange (double start, double end)
{
    const auto& v = ctx.view;
    const double pad = kTransitionGap * v.pixelsPerSecond + 12.0;
    const double x0 = std::max (-8.0, v.xForTime (start) - pad), x1 = std::min (double (getWidth()) + 8.0, v.xForTime (end) + pad);
    if (x1 > x0) repaint (juce::Rectangle<double> (x0, 0.0, x1 - x0, double (getHeight())).getSmallestIntegerContainer());
}

void NoteCanvas::repaintNote (NoteId id)
{
    const auto* t = ctx.activeTrack();
    if (t == nullptr) return;
    for (std::size_t i = 0; i < t->notes.size(); ++i)
        if (t->notes[i].id == id)
        {
            repaint (noteBounds (t->notes[i], displayPitchOf ((int) i)));
            return;
        }
}

int NoteCanvas::buildOutline (const Track& track, const Note& n, float /*centreY*/, float clipLeft, float clipRight)
{
    const auto& v = ctx.view;
    const double x0 = v.xForTime (n.start), x1 = v.xForTime (n.end);
    const double w = x1 - x0;
    const double a = std::max (x0, double (clipLeft) - 4.0), b = std::min (x1, double (clipRight) + 4.0);
    if (b <= a || w <= 0.0) return 0;

    // columns sit on a grid fixed to the note, so a partial repaint draws exactly the same outline
    const double step = w < 12.0 ? std::max (0.75, w / 6.0) : 2.0;
    const int k0 = (int) std::floor ((a - x0) / step), k1 = (int) std::ceil ((b - x0) / step);
    const int count = k1 - k0 + 1;
    const auto& shape = geometry.shape (track, n);
    const double duration = n.end - n.start;
    const double halfWindow = 0.5 * step * (n.srcEnd - n.srcStart) / w;
    const auto pps = (float) v.pixelsPerSemitone;
    const double taper = std::min (5.0, w * 0.3);

    outlineX.resize ((std::size_t) count);
    outlineHalf.resize ((std::size_t) count);
    for (int k = k0; k <= k1; ++k)
    {
        const double x = std::min (x1, x0 + double (k) * step);
        const double tl = n.start + duration * (x - x0) / w;
        const double ts = noteSrcTimeAt (n, tl);
        float half = noteHalfThickness (shape.maxLevelDb (ts - halfWindow, ts + halfWindow) + n.gainDb) * pps;
        if (n.fadeIn > 0.0f && tl - n.start < double (n.fadeIn)) half *= float ((tl - n.start) / double (n.fadeIn));
        if (n.fadeOut > 0.0f && n.end - tl < double (n.fadeOut)) half *= float ((n.end - tl) / double (n.fadeOut));
        const double d = std::min (x - x0, x1 - x);
        if (d < taper) half *= float (std::sqrt ((d + 0.35) / (taper + 0.35)));
        outlineX[(std::size_t) (k - k0)] = float (x);
        outlineHalf[(std::size_t) (k - k0)] = std::max (0.8f, half);
    }
    return count;
}

// ---- background ----------------------------------------------------------------------------------------

void NoteCanvas::paintBackground (juce::Graphics& g, juce::Rectangle<int> clip)
{
    const auto& v = ctx.view;
    const auto& doc = ctx.session.document();
    const auto snapMode = pitchSnapMode (ctx);

    // rows
    std::array<int, 12> rowKind {}; // 0 = outside the scale, 1 = scale note, 2 = tonic
    for (int pc = 0; pc < 12; ++pc)
        rowKind[(std::size_t) pc] = pc == edit::wrapPitchClass (doc.scale.tonic) ? 2 : edit::scaleContains (doc.scale, pc) ? 1 : 0;

    const int lowRow = (int) std::floor (v.pitchForY (clip.getBottom()) - 0.5), highRow = (int) std::ceil (v.pitchForY (clip.getY()) + 0.5);
    const bool rowLines = v.pixelsPerSemitone >= 9.0;
    for (int m = lowRow; m <= highRow; ++m)
    {
        const auto y0 = (float) v.yForPitch (double (m) + 0.5), y1 = (float) v.yForPitch (double (m) - 0.5);
        const int kind = rowKind[(std::size_t) edit::wrapPitchClass (m)];
        g.setColour (kind == 2 ? theme::canvasTonic : kind == 1 ? theme::canvasInScale : theme::canvas);
        g.fillRect (juce::Rectangle<float> ((float) clip.getX(), y0, (float) clip.getWidth(), y1 - y0));
    }

    // chord tones under each chord, when snapping to chords
    if (snapMode == edit::PitchSnap::ChordTones || snapMode == edit::PitchSnap::ChordScale)
    {
        g.setColour (theme::canvasChord);
        for (const auto& chord : doc.chords)
        {
            const auto x0 = (float) v.xForTime (doc.tempo.secondsAtBeat (chord.startBeat)), x1 = (float) v.xForTime (doc.tempo.secondsAtBeat (chord.endBeat));
            if (x1 < (float) clip.getX() || x0 > (float) clip.getRight()) continue;
            const auto tones = edit::chordPitchClasses (chord);
            const float left = std::max (x0, (float) clip.getX()), right = std::min (x1, (float) clip.getRight());
            for (int m = lowRow; m <= highRow; ++m)
                if (std::find (tones.begin(), tones.end(), edit::wrapPitchClass (m)) != tones.end())
                    g.fillRect (juce::Rectangle<float> (left, (float) v.yForPitch (double (m) + 0.5), right - left, (float) v.pixelsPerSemitone));
        }
    }

    if (rowLines)
    {
        g.setColour (theme::rowLine);
        for (int m = lowRow; m <= highRow; ++m)
            g.fillRect (juce::Rectangle<float> ((float) clip.getX(), (float) v.yForPitch (double (m) - 0.5) - 0.5f, (float) clip.getWidth(), 1.0f));
    }

    // time grid
    const auto grid = visibleGrid (ctx, getWidth());
    for (const auto& line : grid.lines)
    {
        const auto x = (float) v.xForTime (line.seconds);
        if (x < (float) clip.getX() - 1.0f || x > (float) clip.getRight() + 1.0f) continue;
        g.setColour (line.isBar ? theme::gridBar : line.isBeat ? theme::gridBeat : theme::gridSub);
        g.fillRect (juce::Rectangle<float> (std::floor (x), (float) clip.getY(), 1.0f, (float) clip.getHeight()));
    }

    // before the project start
    const auto zero = (float) v.xForTime (0.0);
    if (zero > (float) clip.getX())
    {
        g.setColour (theme::window.withAlpha (0.6f));
        g.fillRect (juce::Rectangle<float> ((float) clip.getX(), (float) clip.getY(), zero - (float) clip.getX(), (float) clip.getHeight()));
    }

    if (ctx.engine.isCycleEnabled())
    {
        const auto range = ctx.engine.cycleRange();
        const auto x0 = (float) v.xForTime (range.start), x1 = (float) v.xForTime (range.end);
        if (x1 > x0)
        {
            g.setColour (theme::cycle.withMultipliedAlpha (0.35f));
            g.fillRect (juce::Rectangle<float> (x0, (float) clip.getY(), x1 - x0, (float) clip.getHeight()));
        }
    }
}

// ---- notes ---------------------------------------------------------------------------------------------

void NoteCanvas::paintTrackNotes (juce::Graphics& g, juce::Rectangle<int> clip, const Track& track, const std::vector<float>& pitches, bool reference)
{
    if (pitches.size() != track.notes.size()) return;
    const auto& v = ctx.view;
    const auto [first, last] = visibleNotes (track, v.timeForX (clip.getX() - 6.0), v.timeForX (clip.getRight() + 6.0));
    const auto reach = float (0.75 * v.pixelsPerSemitone + 10.0);
    const auto& selection = ctx.session.selection();

    for (int i = first; i < last; ++i)
    {
        const auto& n = track.notes[(std::size_t) i];
        const auto yc = (float) v.yForPitch (pitches[(std::size_t) i]);
        if (yc + reach < (float) clip.getY() || yc - reach > (float) clip.getBottom()) continue;

        const bool selected = ! reference && selection.count (n.id) != 0;
        const bool pitched = n.kind == NoteKind::Pitched;
        const auto x0 = (float) v.xForTime (n.start), x1 = (float) v.xForTime (n.end);
        const int count = buildOutline (track, n, yc, (float) clip.getX(), (float) clip.getRight());
        if (count == 0) continue;

        float maxHalf = 0.0f;
        for (int k = 0; k < count; ++k) maxHalf = std::max (maxHalf, outlineHalf[(std::size_t) k]);

        // a note narrower than a few pixels is a bar
        if (x1 - x0 < 3.0f)
        {
            g.setColour (reference ? theme::noteReference : selected ? theme::noteSelFill : n.muted ? theme::noteMuted : pitched ? theme::noteFill : theme::noteUnpitched);
            g.fillRect (juce::Rectangle<float> (x0, yc - maxHalf, std::max (1.0f, x1 - x0), maxHalf * 2.0f));
            continue;
        }

        auto& path = scratchPath;
        path.clear();
        path.startNewSubPath (outlineX[0], yc - outlineHalf[0]);
        for (int k = 1; k < count; ++k) path.lineTo (outlineX[(std::size_t) k], yc - outlineHalf[(std::size_t) k]);
        for (int k = count - 1; k >= 0; --k) path.lineTo (outlineX[(std::size_t) k], yc + outlineHalf[(std::size_t) k]);
        path.closeSubPath();

        if (reference)
        {
            g.setColour (theme::noteReference);
            g.fillPath (path);
            continue;
        }

        const bool wide = x1 - x0 >= 6.0f;
        if (n.muted)
        {
            g.setColour (theme::noteMuted.withAlpha (0.75f));
            g.fillPath (path);
            g.setColour (selected ? theme::noteSelOutline : theme::textFaint);
            if (wide) g.strokePath (path, juce::PathStrokeType (1.0f));
        }
        else if (! pitched)
        {
            // unpitched material: a hatched shape instead of a solid body
            const auto colour = selected ? theme::noteSelFill : theme::noteUnpitched;
            g.setColour (colour.withAlpha (0.22f));
            g.fillPath (path);
            g.setColour (colour.withAlpha (0.9f));
            const float spacing = 4.0f;
            for (float x = std::ceil (outlineX[0] / spacing) * spacing; x <= outlineX[(std::size_t) count - 1]; x += spacing)
            {
                // outline columns are evenly spaced: find the column left of x
                const float stepX = count > 1 ? (outlineX[(std::size_t) count - 1] - outlineX[0]) / float (count - 1) : 1.0f;
                const auto k = (std::size_t) juce::jlimit (0, count - 1, (int) ((x - outlineX[0]) / std::max (0.01f, stepX)));
                const float h = outlineHalf[k];
                g.fillRect (juce::Rectangle<float> (x - 0.5f, yc - h, 1.0f, h * 2.0f));
            }
            g.setColour (selected ? theme::noteSelOutline : colour);
            if (wide) g.strokePath (path, juce::PathStrokeType (1.0f));
        }
        else
        {
            const auto top = selected ? theme::noteSelFillLight : theme::noteFillLight, bottom = selected ? theme::noteSelFill : theme::noteFill;
            if (wide) g.setGradientFill (juce::ColourGradient (top, 0.0f, yc - maxHalf, bottom, 0.0f, yc + maxHalf * 0.6f, false));
            else g.setColour (bottom);
            g.fillPath (path);
            if (wide)
            {
                g.setColour (selected ? theme::noteSelOutline : theme::noteOutline);
                g.strokePath (path, juce::PathStrokeType (selected ? 1.3f : 1.0f));
            }
        }

        // marker for notes that carry edits: a small pip above the start
        if (wide && x1 - x0 >= 10.0f && n.isEdited (track.offset))
        {
            g.setColour (theme::noteEdited);
            g.fillEllipse (x0 + 2.0f, yc - maxHalf - 7.0f, 4.0f, 4.0f);
        }
    }
}

void NoteCanvas::paintPitchCurves (juce::Graphics& g, juce::Rectangle<int> clip, const Track& track)
{
    const auto& v = ctx.view;
    if (! v.showPitchCurves || track.pitch == nullptr) return;
    const float strength = juce::jlimit (0.0f, 1.0f, float ((v.pixelsPerSecond - 14.0) / 50.0));
    if (strength <= 0.0f) return;

    const double tLeft = v.timeForX (clip.getX() - 4.0), tRight = v.timeForX (clip.getRight() + 4.0);
    auto [first, last] = visibleNotes (track, tLeft - kTransitionGap, tRight + kTransitionGap);
    juce::Path curves, transitions, originals;

    bool havePrevious = false;
    float prevX = 0.0f, prevY = 0.0f;
    double prevEnd = 0.0;
    const auto pointOf = [&] (const Note& n, const NotePitchCurve& c, std::size_t k)
    {
        const double ts = std::clamp (c.srcTimeOf (k), n.srcStart, n.srcEnd);
        return juce::Point<float> ((float) v.xForTime (noteTimelineTimeAt (n, ts)), (float) v.yForPitch (editedPitch (n, c, k)));
    };

    for (int i = first; i < last; ++i)
    {
        const auto& n = track.notes[(std::size_t) i];
        if (n.kind != NoteKind::Pitched) { havePrevious = false; continue; }
        const auto& c = geometry.curve (track, n);
        if (c.empty()) { havePrevious = false; continue; }

        // the curve is drawn where a pitch was really detected; transitions join the voiced ends of neighbours
        std::size_t firstVoiced = 0, lastVoiced = c.size() - 1;
        while (firstVoiced < c.size() && ! c.valid[firstVoiced]) ++firstVoiced;
        if (firstVoiced == c.size()) { havePrevious = false; continue; }
        while (lastVoiced > firstVoiced && ! c.valid[lastVoiced]) --lastVoiced;

        const auto startPoint = pointOf (n, c, firstVoiced), endPoint = pointOf (n, c, lastVoiced);
        if (havePrevious && n.start - prevEnd <= kTransitionGap)
        {
            transitions.startNewSubPath (prevX, prevY);
            transitions.lineTo (startPoint);
        }
        havePrevious = true;
        prevX = endPoint.x;
        prevY = endPoint.y;
        prevEnd = n.end;

        if (n.end < tLeft || n.start > tRight) continue;

        // samples inside the clip (and one beyond on each side), thinned to about one per pixel
        const double srcA = noteSrcTimeAt (n, std::max (n.start, tLeft)), srcB = noteSrcTimeAt (n, std::min (n.end, tRight));
        const double pxPerFrame = c.hopSeconds * (n.end - n.start) / std::max (1.0e-9, n.srcEnd - n.srcStart) * v.pixelsPerSecond;
        const auto stride = (std::size_t) std::max (1.0, std::floor (1.2 / std::max (1.0e-6, pxPerFrame)));
        const bool ghost = pitchEdited (n);

        auto k0 = (std::size_t) std::max (0.0, std::floor ((srcA - c.firstFrameTime) / c.hopSeconds) - 1.0);
        k0 = std::max (firstVoiced, k0 / stride * stride); // stay on the same samples whatever the clip
        const auto k1 = std::min (lastVoiced, (std::size_t) std::max (0.0, std::ceil ((srcB - c.firstFrameTime) / c.hopSeconds) + double (stride)));
        bool penDown = false;
        for (std::size_t k = k0; k <= k1; k += stride)
        {
            if (! c.valid[k]) { penDown = false; continue; }
            const auto point = pointOf (n, c, k);
            if (penDown) curves.lineTo (point); else curves.startNewSubPath (point);
            if (ghost)
            {
                const auto y = (float) v.yForPitch (c.original[k]);
                if (penDown) originals.lineTo (point.x, y); else originals.startNewSubPath (point.x, y);
            }
            penDown = true;
        }
    }

    if (! originals.isEmpty())
    {
        g.setColour (theme::pitchCurveOrig.withMultipliedAlpha (strength));
        g.strokePath (originals, juce::PathStrokeType (1.0f));
    }
    g.setColour (theme::pitchCurve.withAlpha (0.38f * strength));
    g.strokePath (transitions, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    // a dark edge under the curve keeps it readable on the light bodies of the notes
    g.setColour (theme::noteOutline.withAlpha (0.55f * strength));
    g.strokePath (curves, juce::PathStrokeType (2.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (theme::pitchCurve.withAlpha (0.95f * strength));
    g.strokePath (curves, juce::PathStrokeType (1.15f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void NoteCanvas::paintOverlays (juce::Graphics& g, juce::Rectangle<int> clip, const Track& track)
{
    const auto& v = ctx.view;
    if (activePitches.size() != track.notes.size()) return;
    const auto [first, last] = visibleNotes (track, v.timeForX (clip.getX() - 8.0), v.timeForX (clip.getRight() + 8.0));
    const float band = bandHalfHeight();
    const auto tool = v.tool;

    for (int i = first; i < last; ++i)
    {
        const auto& n = track.notes[(std::size_t) i];
        const auto yc = (float) v.yForPitch (activePitches[(std::size_t) i]);
        const auto x0 = (float) v.xForTime (n.start), x1 = (float) v.xForTime (n.end);

        // separation to the note joined on the right
        if (i + 1 < (int) track.notes.size() && std::abs (track.notes[(std::size_t) i + 1].start - n.end) <= edit::kJoinTolerance)
        {
            const auto yn = (float) v.yForPitch (activePitches[(std::size_t) i + 1]);
            const bool hot = hover.zone == Zone::Separation && hover.sepLeft == n.id;
            const bool dragged = drag.kind == DragKind::Separation && drag.hit.sepLeft == n.id;
            const float reach = band + 3.0f;
            // zoomed far out the boundaries would turn into a fence: let them fade unless they are what is being edited
            const float zoomFade = tool == Tool::Separation ? 1.0f : juce::jlimit (0.0f, 1.0f, float ((v.pixelsPerSecond - 24.0) / 60.0));
            if (zoomFade <= 0.0f && ! hot && ! dragged) continue;
            g.setColour (hot || dragged ? theme::separation : theme::separation.withAlpha ((tool == Tool::Separation ? 0.7f : 0.4f) * zoomFade));
            g.fillRect (juce::Rectangle<float> (x1 - (hot || dragged ? 1.0f : 0.5f), std::min (yc, yn) - reach, hot || dragged ? 2.0f : 1.0f,
                                                std::abs (yn - yc) + reach * 2.0f));
        }

        // time handles
        for (std::size_t h = 0; h < n.timeHandles.size(); ++h)
        {
            const auto hx = (float) v.xForTime (n.timeHandles[h].dstTime);
            const bool hot = hover.zone == Zone::Handle && hover.id == n.id && hover.handle == (int) h;
            g.setColour (hot ? theme::warn : theme::warn.withAlpha (tool == Tool::TimeHandle ? 0.9f : 0.55f));
            g.fillRect (juce::Rectangle<float> (hx - 0.5f, yc - band, 1.0f, band * 2.0f));
            juce::Path p;
            p.addTriangle (hx - 4.0f, yc - band - 1.0f, hx + 4.0f, yc - band - 1.0f, hx, yc - band + 5.0f);
            g.fillPath (p);
        }

        if (x1 - x0 < 8.0f) continue;

        const bool emphasised = hover.id == n.id || ctx.session.isSelected (n.id);
        if (tool == Tool::Formant && n.kind == NoteKind::Pitched && (n.formantShift != 0.0f || emphasised))
        {
            // where the formants sit relative to the note
            const auto fy = (float) v.yForPitch (double (activePitches[(std::size_t) i]) + double (n.formantShift));
            g.setColour (theme::warn.withAlpha (n.formantShift != 0.0f ? 0.95f : 0.6f));
            g.fillRoundedRectangle (x0 + 2.0f, fy - 1.5f, x1 - x0 - 4.0f, 3.0f, 1.5f);
        }
        else if (tool == Tool::Fade && (n.fadeIn > 0.0f || n.fadeOut > 0.0f || emphasised))
        {
            const auto fi = (float) v.xForTime (n.start + double (n.fadeIn)), fo = (float) v.xForTime (n.end - double (n.fadeOut));
            g.setColour (theme::text.withAlpha (0.4f));
            if (n.fadeIn > 0.0f) g.drawLine (x0, yc, fi, yc - band, 1.0f);
            if (n.fadeOut > 0.0f) g.drawLine (fo, yc - band, x1, yc, 1.0f);
            g.setColour (theme::text.withAlpha (0.9f));
            g.fillEllipse (fi - 3.0f, yc - band - 3.0f, 6.0f, 6.0f);
            g.fillEllipse (fo - 3.0f, yc - band - 3.0f, 6.0f, 6.0f);
        }
        else if (tool == Tool::AttackSpeed && n.attackSpeed != 0.0f)
        {
            g.setColour (theme::warn);
            const float len = 10.0f * n.attackSpeed;
            g.fillRect (juce::Rectangle<float> (x0 - 1.0f, len > 0 ? yc - band - len : yc - band, 2.0f, std::abs (len)));
        }

        // zones of the note under the pointer
        if (hover.id == n.id && drag.kind == DragKind::None)
        {
            g.setColour (theme::text.withAlpha (0.8f));
            if (hover.zone == Zone::StartEdge) g.fillRoundedRectangle (x0 - 1.0f, yc - band * 0.7f, 3.0f, band * 1.4f, 1.5f);
            else if (hover.zone == Zone::EndEdge) g.fillRoundedRectangle (x1 - 2.0f, yc - band * 0.7f, 3.0f, band * 1.4f, 1.5f);
            else if (hover.zone == Zone::Top)
            {
                g.setColour (theme::text.withAlpha (0.45f));
                g.fillRect (juce::Rectangle<float> (x0 + 2.0f, yc - band, x1 - x0 - 4.0f, 1.0f));
            }
        }
    }
}

void NoteCanvas::paintReadout (juce::Graphics& g)
{
    if (readout.isEmpty() || readoutBounds.isEmpty()) return;
    const auto r = readoutBounds.toFloat().reduced (1.0f);
    g.setColour (theme::popup);
    g.fillRoundedRectangle (r, theme::corner);
    g.setColour (theme::outline.brighter (0.3f));
    g.drawRoundedRectangle (r, theme::corner, 1.0f);
    g.setColour (theme::text);
    g.setFont (theme::font (12.5f, true));
    g.drawText (readout, readoutBounds, juce::Justification::centred, false);
}

juce::Rectangle<int> NoteCanvas::statusBounds() const
{
    return juce::Rectangle<int> (0, 0, 380, 104).withCentre (getLocalBounds().getCentre());
}

void NoteCanvas::paintStatus (juce::Graphics& g)
{
    const auto* track = ctx.activeTrack();
    const auto jobs = ctx.engine.jobs();
    const JobInfo* job = nullptr;
    for (const auto& j : jobs)
        if ((track != nullptr && j.track == track->id) || (j.track == 0 && (track == nullptr || track->notes.empty())))
        {
            job = &j;
            break;
        }
    const bool hasNotes = track != nullptr && ! track->notes.empty();
    const auto box = statusBounds().toFloat();

    if (job != nullptr)
    {
        g.setColour (theme::popup.withAlpha (0.94f));
        g.fillRoundedRectangle (box, theme::corner * 2.0f);
        g.setColour (theme::outline);
        g.drawRoundedRectangle (box, theme::corner * 2.0f, 1.0f);
        auto area = box.reduced (22.0f, 18.0f);
        const juce::String stage = job->stage == JobInfo::Stage::Queued ? "Waiting" : job->stage == JobInfo::Stage::Loading ? "Loading audio" : "Detecting notes";
        g.setColour (theme::text);
        g.setFont (theme::font (15.0f, true));
        g.drawText (stage, area.removeFromTop (22.0f), juce::Justification::centredLeft, true);
        g.setColour (theme::textDim);
        g.setFont (theme::font (12.5f));
        g.drawText (job->name, area.removeFromTop (20.0f), juce::Justification::centredLeft, true);
        area.removeFromTop (12.0f);
        auto bar = area.removeFromTop (6.0f);
        g.setColour (theme::control);
        g.fillRoundedRectangle (bar, 3.0f);
        g.setColour (theme::accent);
        g.fillRoundedRectangle (bar.withWidth (std::max (6.0f, bar.getWidth() * juce::jlimit (0.0f, 1.0f, job->progress))), 3.0f);
        return;
    }

    if (hasNotes) return;

    g.setColour (fileHover ? theme::accent : theme::textDim);
    g.setFont (theme::font (18.0f, true));
    const bool empty = track == nullptr || track->audio == nullptr;
    auto area = box;
    g.drawText (empty ? "Drop an audio file here" : "No notes were found in this track", area.removeFromTop (58.0f), juce::Justification::centredBottom, true);
    g.setColour (theme::textFaint);
    g.setFont (theme::font (13.0f));
    const juce::String hint = ! empty ? "Try another algorithm for this track"
                            : ctx.commands.has (Command::ImportAudio) ? "or click to import a recording   -   WAV, AIFF, FLAC, OGG, MP3"
                                                                      : "WAV, AIFF, FLAC, OGG or MP3";
    g.drawText (hint, area.removeFromTop (30.0f), juce::Justification::centred, true);
}

// ---- paint ---------------------------------------------------------------------------------------------

void NoteCanvas::paint (juce::Graphics& g)
{
    const auto started = juce::Time::getHighResolutionTicks();
    const auto clip = g.getClipBounds();
    const auto& doc = ctx.session.document();
    const auto* active = ctx.activeTrack();

    paintBackground (g, clip);

    if (ctx.view.showReferenceTracks)
        for (const auto& t : doc.tracks)
        {
            if (! t.showAsReference || (active != nullptr && t.id == active->id) || t.notes.empty()) continue;
            auto& pitches = referencePitches[t.id];
            if (pitches.size() != t.notes.size()) pitches = displayPitches (t);
            paintTrackNotes (g, clip, t, pitches, true);
        }

    if (active != nullptr)
    {
        paintTrackNotes (g, clip, *active, activePitches, false);
        paintPitchCurves (g, clip, *active);
        paintOverlays (g, clip, *active);
    }

    if (! rubberBand.isEmpty())
    {
        g.setColour (theme::select.withAlpha (0.12f));
        g.fillRect (rubberBand);
        g.setColour (theme::select.withAlpha (0.9f));
        g.drawRect (rubberBand, 1.0f);
    }

    const auto px = (float) ctx.view.xForTime (playhead);
    if (px >= (float) clip.getX() - 2.0f && px <= (float) clip.getRight() + 2.0f)
    {
        g.setColour (theme::playhead);
        g.fillRect (juce::Rectangle<float> (std::floor (px), (float) clip.getY(), 1.5f, (float) clip.getHeight()));
    }

    paintStatus (g);
    paintReadout (g);

    if (fileHover)
    {
        g.setColour (theme::accent.withAlpha (0.8f));
        g.drawRect (getLocalBounds().toFloat().reduced (1.0f), 2.0f);
    }

    paintMs = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - started) * 1000.0;
    if (paintStats)
        std::fprintf (stderr, "[paint] %.2f ms  clip %dx%d  notes %d\n", paintMs, clip.getWidth(), clip.getHeight(),
                      active != nullptr ? (int) active->notes.size() : 0);
}
} // namespace vm::ui::noteeditor
