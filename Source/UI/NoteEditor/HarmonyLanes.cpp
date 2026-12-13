#include "UI/NoteEditor/HarmonyLanes.h"
#include "UI/NoteEditor/NoteCanvas.h"

namespace vm::ui::noteeditor
{
namespace
{
    constexpr float kBoundarySlop = 4.0f;

    void forwardWheel (AppContext& ctx, const std::function<juce::Rectangle<int>()>& canvasSize, juce::Component& self, const juce::MouseEvent& e,
                       const juce::MouseWheelDetails& wheel)
    {
        const auto size = canvasSize ? canvasSize() : self.getLocalBounds();
        auto mods = e.mods;
        if (! mods.isCommandDown() && ! mods.isCtrlDown() && ! mods.isAltDown()) mods = mods.withFlags (juce::ModifierKeys::shiftModifier);
        wheelNavigate (ctx, { e.position.x, (float) size.getHeight() * 0.5f }, mods, wheel, size);
    }
}

// ---- key lane --------------------------------------------------------------------------------------------

KeyLane::KeyLane (AppContext& c) : ctx (c) { setOpaque (true); }

juce::Rectangle<int> KeyLane::labelBounds() const
{
    const auto text = prettyAccidentals (edit::keyName (ctx.session.document().scale));
    const int w = juce::GlyphArrangement::getStringWidthInt (theme::font (12.0f, true), text) + 30;
    return juce::Rectangle<int> (6, 2, w, getHeight() - 5);
}

void KeyLane::paint (juce::Graphics& g)
{
    const auto& doc = ctx.session.document();
    g.fillAll (theme::panel);

    const auto r = labelBounds().toFloat();
    g.setColour (isMouseOver() ? theme::controlHover : theme::control);
    g.fillRoundedRectangle (r, theme::corner);
    g.setColour (theme::accent);
    g.fillRoundedRectangle (r.withWidth (3.0f), 1.5f);
    g.setColour (theme::text);
    g.setFont (theme::font (12.0f, true));
    g.drawText (prettyAccidentals (edit::keyName (doc.scale)), r.withTrimmedLeft (10.0f).withTrimmedRight (14.0f), juce::Justification::centredLeft, false);
    juce::Path chevron;
    const float cx = r.getRight() - 9.0f, cy = r.getCentreY();
    chevron.startNewSubPath (cx - 3.0f, cy - 1.5f);
    chevron.lineTo (cx, cy + 1.5f);
    chevron.lineTo (cx + 3.0f, cy - 1.5f);
    g.setColour (theme::textDim);
    g.strokePath (chevron, juce::PathStrokeType (1.3f));

    // tuning, when it is not plain 440 Hz equal temperament
    const bool equal = std::all_of (doc.tuning.centsOffset.begin(), doc.tuning.centsOffset.end(), [] (float c) { return c == 0.0f; });
    if (! equal || std::abs (doc.tuning.referenceHz - 440.0) > 0.005)
    {
        g.setColour (theme::textFaint);
        g.setFont (theme::font (11.0f));
        g.drawText (juce::String (doc.tuning.name) + ",  A = " + juce::String (doc.tuning.referenceHz, 1) + " Hz",
                    getLocalBounds().withTrimmedLeft ((int) r.getRight() + 12), juce::Justification::centredLeft, false);
    }

    g.setColour (theme::outline);
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
}

void KeyLane::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || ! ctx.commands.has (Command::EditScale)) showMenu();
    else if (labelBounds().contains (e.getPosition())) ctx.commands.perform (Command::EditScale);
}

void KeyLane::showMenu()
{
    const auto& scale = ctx.session.document().scale;
    juce::PopupMenu menu, tonics, scales;
    const auto sharps = edit::accidentalsForKey (scale);
    for (int pc = 0; pc < 12; ++pc)
        tonics.addItem (100 + pc, prettyAccidentals (edit::pitchClassName (pc, sharps)), true, edit::wrapPitchClass (scale.tonic) == pc);
    const auto& presets = edit::scalePresets();
    for (std::size_t i = 0; i < presets.size(); ++i) scales.addItem (200 + (int) i, presets[i].name, true, presets[i].name == scale.name);
    menu.addSubMenu ("Tonic", tonics);
    menu.addSubMenu ("Scale", scales);
    menu.addItem (1, "Relative Key", ! (edit::relativeKey (scale).tonic == scale.tonic && edit::relativeKey (scale).name == scale.name));
    if (ctx.commands.has (Command::EditScale) || ctx.commands.has (Command::DetectKey)) menu.addSeparator();
    if (ctx.commands.has (Command::EditScale)) menu.addItem (2, "Edit Scale...", ctx.commands.isEnabled (Command::EditScale));
    if (ctx.commands.has (Command::DetectKey)) menu.addItem (3, "Detect Key", ctx.commands.isEnabled (Command::DetectKey));

    juce::Component::SafePointer<KeyLane> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (labelBounds())), [safe] (int result)
    {
        if (safe == nullptr || result == 0) return;
        auto& ctx = safe->ctx;
        if (result == 2) ctx.commands.perform (Command::EditScale);
        else if (result == 3) ctx.commands.perform (Command::DetectKey);
        else
            ctx.session.perform ("Change Key", [result] (Document& doc)
            {
                if (result == 1) edit::setScale (doc, edit::relativeKey (doc.scale));
                else if (result >= 200) edit::setKey (doc, doc.scale.tonic, edit::scalePresets()[(std::size_t) (result - 200)].name);
                else if (result >= 100) edit::setKey (doc, result - 100, doc.scale.name);
                return RenderRanges();
            });
    });
}

void KeyLane::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) { forwardWheel (ctx, canvasSize, *this, e, wheel); }

// ---- chord lane ------------------------------------------------------------------------------------------

ChordLane::ChordLane (AppContext& c) : ctx (c)
{
    setOpaque (true);
    setWantsKeyboardFocus (false);
}

ChordLane::~ChordLane()
{
    if (gesture && ctx.session.isGestureActive()) ctx.session.endGesture();
}

double ChordLane::beatAt (float x) const { return ctx.session.document().tempo.beatAtSeconds (ctx.view.timeForX (x)); }

juce::Rectangle<float> ChordLane::cellBounds (const ChordEvent& c) const
{
    const auto& tempo = ctx.session.document().tempo;
    const auto x0 = (float) ctx.view.xForTime (tempo.secondsAtBeat (c.startBeat)), x1 = (float) ctx.view.xForTime (tempo.secondsAtBeat (c.endBeat));
    return { x0, 2.0f, x1 - x0, (float) getHeight() - 5.0f };
}

ChordLane::Hit ChordLane::hitTest (float x) const
{
    Hit h;
    const auto& chords = ctx.session.document().chords;
    for (std::size_t i = 0; i < chords.size(); ++i)
    {
        const auto r = cellBounds (chords[i]);
        if (x < r.getX() - kBoundarySlop || x > r.getRight() + kBoundarySlop) continue;
        const bool wide = r.getWidth() >= 14.0f;
        Part part = Part::Body;
        if (std::abs (x - r.getRight()) <= kBoundarySlop && (wide || x >= r.getCentreX())) part = Part::End;
        else if (std::abs (x - r.getX()) <= kBoundarySlop && (wide || x < r.getCentreX())) part = Part::Start;
        else if (x < r.getX() || x > r.getRight()) continue;
        // between two touching chords the boundary belongs to the left one's end, so both follow
        if (h.index >= 0 && h.part == Part::End) break;
        h.index = (int) i;
        h.part = part;
        if (part != Part::Start) break;
    }
    return h;
}

void ChordLane::paint (juce::Graphics& g)
{
    const auto& doc = ctx.session.document();
    g.fillAll (theme::panel);

    // bar lines keep the lane readable against the ruler
    const auto grid = visibleGrid (ctx, getWidth());
    g.setColour (theme::outline);
    for (const auto& line : grid.lines)
        if (line.isBar) g.fillRect (juce::Rectangle<float> ((float) std::floor (ctx.view.xForTime (line.seconds)), 0.0f, 1.0f, (float) getHeight()));

    if (doc.chords.empty())
    {
        g.setColour (theme::textFaint);
        g.setFont (theme::font (11.0f));
        g.drawText (ctx.commands.has (Command::DetectChords) ? "No chords yet: double-click to add one, right-click to detect them" : "No chords yet: double-click to add one",
                    getLocalBounds().withTrimmedLeft (10), juce::Justification::centredLeft, false);
    }

    g.setFont (theme::font (12.0f, true));
    for (std::size_t i = 0; i < doc.chords.size(); ++i)
    {
        const auto r = cellBounds (doc.chords[i]);
        if (r.getRight() < 0.0f || r.getX() > (float) getWidth()) continue;
        const bool hot = hover.index == (int) i || pressed.index == (int) i;
        const auto cell = r.withTrimmedLeft (0.5f).withTrimmedRight (1.0f);
        g.setColour (hot ? theme::controlActive : theme::control);
        g.fillRoundedRectangle (cell, 3.0f);
        if (hot && (hover.part == Part::Start || pressed.part == Part::Start))
        {
            g.setColour (theme::accent);
            g.fillRect (cell.withWidth (2.0f));
        }
        if (hot && (hover.part == Part::End || pressed.part == Part::End))
        {
            g.setColour (theme::accent);
            g.fillRect (cell.withLeft (cell.getRight() - 2.0f));
        }
        if (cell.getWidth() >= 16.0f)
        {
            g.setColour (theme::text);
            // the label stays in view while its chord is partly scrolled out
            const float left = std::max (cell.getX(), 0.0f) + 6.0f;
            g.drawText (prettyAccidentals (edit::formatChord (doc.chords[i], &doc.scale)), juce::Rectangle<float> (left, cell.getY(), cell.getRight() - left - 3.0f, cell.getHeight()),
                        juce::Justification::centredLeft, true); // "Cd" for a cut-off "Cdim" would read as another chord
        }
    }

    g.setColour (theme::outline);
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
}

void ChordLane::documentChanged()
{
    if (editor != nullptr && ! gesture) closeEditor (false);
    repaint();
}

void ChordLane::viewChanged()
{
    if (editor != nullptr)
    {
        const auto& chords = ctx.session.document().chords;
        ChordEvent span;
        span.startBeat = editStart;
        span.endBeat = editEnd;
        if (editIndex >= 0 && editIndex < (int) chords.size()) span = chords[(std::size_t) editIndex];
        auto r = cellBounds (span).getSmallestIntegerContainer();
        editor->setBounds (r.withWidth (std::max (r.getWidth(), 70)).withY (1).withHeight (getHeight() - 3));
    }
    repaint();
}

void ChordLane::mouseMove (const juce::MouseEvent& e)
{
    const auto h = hitTest (e.position.x);
    if (h.index != hover.index || h.part != hover.part)
    {
        hover = h;
        repaint();
    }
    setMouseCursor (h.part == Part::Start || h.part == Part::End ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
}

void ChordLane::mouseExit (const juce::MouseEvent&)
{
    hover = Hit();
    repaint();
}

void ChordLane::mouseDown (const juce::MouseEvent& e)
{
    closeEditor (true);
    pressed = hitTest (e.position.x);
    if (e.mods.isPopupMenu())
    {
        const auto hit = pressed;
        pressed = Hit();
        showMenu (hit, e.position.x);
    }
}

void ChordLane::mouseDrag (const juce::MouseEvent& e)
{
    if (pressed.index < 0 || pressed.part == Part::Body || pressed.part == Part::None) return;
    if (! gesture)
    {
        if (std::abs (e.getDistanceFromDragStartX()) < 3) return;
        ctx.session.beginGesture ("Move Chord Boundary");
        gesture = true;
    }
    const auto& tempo = ctx.session.document().tempo;
    double beat = beatAt (e.position.x);
    if (timeSnapActive (ctx, e.mods)) beat = edit::snapBeatToGrid (tempo, beat, snapGrid (ctx));
    const int index = pressed.index;
    const bool start = pressed.part == Part::Start;
    ctx.session.updateGesture ([=] (Document& doc)
    {
        if (start) edit::moveChordStart (doc, index, beat);
        else edit::moveChordEnd (doc, index, beat);
        return RenderRanges();
    });
}

void ChordLane::mouseUp (const juce::MouseEvent&)
{
    if (gesture && ctx.session.isGestureActive()) ctx.session.endGesture();
    gesture = false;
    pressed = Hit();
    repaint();
}

void ChordLane::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) return;
    const auto& doc = ctx.session.document();
    const auto hit = hitTest (e.position.x);
    if (hit.index >= 0)
    {
        openEditor (hit.index, doc.chords[(std::size_t) hit.index].startBeat, doc.chords[(std::size_t) hit.index].endBeat);
        return;
    }
    // empty space: a new chord over the bar under the pointer, as far as it is free
    const double beat = beatAt (e.position.x);
    if (beat < 0.0) return;
    const int bar = edit::barAtBeat (doc.tempo, beat);
    double start = edit::beatAtBar (doc.tempo, bar), end = edit::beatAtBar (doc.tempo, bar + 1);
    for (const auto& c : doc.chords)
    {
        if (c.endBeat <= beat) start = std::max (start, c.endBeat);
        if (c.startBeat > beat) end = std::min (end, c.startBeat);
    }
    if (end - start >= edit::kMinChordBeats) openEditor (-1, start, end);
}

void ChordLane::openEditor (int index, double startBeat, double endBeat)
{
    closeEditor (false);
    const auto& doc = ctx.session.document();
    editIndex = index;
    editStart = startBeat;
    editEnd = endBeat;
    editor = std::make_unique<juce::TextEditor>();
    editor->setFont (theme::font (12.5f, true));
    editor->setColour (juce::TextEditor::backgroundColourId, theme::popup);
    editor->setColour (juce::TextEditor::textColourId, theme::text);
    editor->setColour (juce::TextEditor::outlineColourId, theme::accentDeep);
    editor->setColour (juce::TextEditor::focusedOutlineColourId, theme::accent);
    editor->setColour (juce::TextEditor::highlightColourId, theme::selectDeep);
    editor->setColour (juce::TextEditor::highlightedTextColourId, theme::text);
    editor->setColour (juce::CaretComponent::caretColourId, theme::accent);
    editor->setJustification (juce::Justification::centredLeft);
    editor->setIndents (5, 0);
    editor->setSelectAllWhenFocused (true);
    if (index >= 0 && index < (int) doc.chords.size()) editor->setText (edit::formatChord (doc.chords[(std::size_t) index], &doc.scale), false);
    editor->onReturnKey = [this] { closeEditor (true); };
    editor->onEscapeKey = [this] { closeEditor (false); };
    editor->onFocusLost = [this] { closeEditor (true); };
    addAndMakeVisible (*editor);
    viewChanged();
    editor->grabKeyboardFocus();
}

void ChordLane::closeEditor (bool commit)
{
    if (editor == nullptr || closing) return;
    closing = true;
    const auto text = editor->getText().trim().toStdString();
    const int index = editIndex;
    const double start = editStart, end = editEnd;
    auto dying = std::move (editor);
    dying->onFocusLost = nullptr;
    removeChildComponent (dying.get());
    // the editor may be in the middle of one of its own callbacks
    juce::MessageManager::callAsync ([d = std::shared_ptr<juce::TextEditor> (std::move (dying))] {});

    if (commit)
    {
        if (text.empty())
        {
            if (index >= 0) ctx.session.perform ("Remove Chord", [=] (Document& doc) { edit::removeChord (doc, index); return RenderRanges(); });
        }
        else if (edit::parseChord (text).has_value())
        {
            ctx.session.perform (index >= 0 ? "Change Chord" : "Add Chord", [=] (Document& doc)
            {
                if (index >= 0) edit::replaceChord (doc, index, text);
                else edit::setChord (doc, start, end, std::string_view (text));
                return RenderRanges();
            });
        }
    }
    closing = false;
    repaint();
}

bool ChordLane::keyPressed (const juce::KeyPress&) { return false; }

void ChordLane::showMenu (const Hit& hit, float x)
{
    const auto& doc = ctx.session.document();
    const int count = (int) doc.chords.size();
    juce::PopupMenu menu;
    double beat = beatAt (x);
    beat = edit::snapBeatToGrid (doc.tempo, beat, snapGrid (ctx));
    if (hit.index >= 0)
    {
        const auto& c = doc.chords[(std::size_t) hit.index];
        menu.addItem (1, "Edit Symbol...");
        menu.addItem (2, "Split Here", beat - c.startBeat >= edit::kMinChordBeats && c.endBeat - beat >= edit::kMinChordBeats);
        menu.addItem (3, "Merge with Next", hit.index + 1 < count);
        menu.addItem (4, "Remove");
        menu.addSeparator();
    }
    menu.addItem (5, "Remove All Chords", count > 0);
    if (ctx.commands.has (Command::DetectChords) || ctx.commands.has (Command::DetectKey)) menu.addSeparator();
    if (ctx.commands.has (Command::DetectChords)) menu.addItem (6, "Detect Chords", ctx.commands.isEnabled (Command::DetectChords));
    if (ctx.commands.has (Command::DetectKey)) menu.addItem (7, "Detect Key", ctx.commands.isEnabled (Command::DetectKey));

    juce::Component::SafePointer<ChordLane> safe (this);
    const int index = hit.index;
    menu.showMenuAsync (juce::PopupMenu::Options(), [safe, index, beat] (int result)
    {
        if (safe == nullptr || result == 0) return;
        auto& self = *safe;
        const auto& chords = self.ctx.session.document().chords;
        switch (result)
        {
            case 1:
                if (index >= 0 && index < (int) chords.size()) self.openEditor (index, chords[(std::size_t) index].startBeat, chords[(std::size_t) index].endBeat);
                break;
            case 2: self.ctx.session.perform ("Split Chord", [=] (Document& doc) { edit::splitChord (doc, index, beat); return RenderRanges(); }); break;
            case 3: self.ctx.session.perform ("Merge Chords", [=] (Document& doc) { edit::mergeChords (doc, index, index + 1); return RenderRanges(); }); break;
            case 4: self.ctx.session.perform ("Remove Chord", [=] (Document& doc) { edit::removeChord (doc, index); return RenderRanges(); }); break;
            case 5: self.ctx.session.perform ("Remove All Chords", [] (Document& doc) { edit::clearChords (doc); return RenderRanges(); }); break;
            case 6: self.ctx.commands.perform (Command::DetectChords); break;
            case 7: self.ctx.commands.perform (Command::DetectKey); break;
            default: break;
        }
    });
}

void ChordLane::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) { forwardWheel (ctx, canvasSize, *this, e, wheel); }
} // namespace vm::ui::noteeditor
