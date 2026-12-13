#include "UI/NoteEditor/EditorCommon.h"
#include "ToolBar.h"
#include "UI/Panels/Dialogs.h"

namespace vm::ui
{
namespace
{
/** (juce::String (double, 0) means "as many decimals as it takes", not "none") */
juce::String plainText (double v, int decimals)
{
    return decimals > 0 ? juce::String (v, decimals) : juce::String (juce::int64 (std::llround (v)));
}

juce::String signedText (double v, int decimals, const char* unit)
{
    const double rounded = std::round (v * std::pow (10.0, decimals)) / std::pow (10.0, decimals);
    return (rounded > 0.0 ? "+" : "") + plainText (rounded == 0.0 ? 0.0 : rounded, decimals) + " " + unit;
}

bool parseNumber (const juce::String& text, double& out)
{
    const auto t = text.trim().replaceCharacter (',', '.').retainCharacters ("+-0123456789.");
    if (! t.containsAnyOf ("0123456789")) return false;
    out = t.getDoubleValue();
    return true;
}

/** "A4", "c#3", "Bb" (octave nearest to the current pitch), or a MIDI note number. */
bool parseNoteName (const juce::String& text, double current, double& midi)
{
    const auto t = text.trim();
    if (t.isEmpty()) return false;
    static const int classes[] { 9, 11, 0, 2, 4, 5, 7 }; // A B C D E F G
    const auto letter = juce::CharacterFunctions::toUpperCase (t[0]);
    if (letter < 'A' || letter > 'G') return parseNumber (t, midi) && midi >= 0.0 && midi <= 127.0;

    int pitchClass = classes[letter - 'A'];
    int i = 1;
    while (i < t.length() && (t[i] == '#' || t[i] == 'b' || t[i] == 0x266f || t[i] == 0x266d))
    {
        pitchClass += (t[i] == '#' || t[i] == 0x266f) ? 1 : -1;
        ++i;
    }
    const auto rest = t.substring (i).trim();
    if (rest.isEmpty())
    {
        // no octave: the nearest note of that name
        const int base = juce::roundToInt (current);
        int best = base;
        for (int candidate = base - 6; candidate <= base + 6; ++candidate)
            if (edit::wrapPitchClass (candidate) == edit::wrapPitchClass (pitchClass)) best = candidate;
        midi = best;
        return true;
    }
    if (! rest.containsOnly ("-0123456789")) return false;
    midi = double ((rest.getIntValue() + 1) * 12 + pitchClass);
    return midi >= 0.0 && midi <= 127.0;
}

/** "1:02.345", "62.345" -> seconds. */
bool parseTime (const juce::String& text, double& seconds)
{
    const auto t = text.trim();
    if (t.containsChar (':'))
    {
        double s = 0.0;
        if (! parseNumber (t.fromLastOccurrenceOf (":", false, false), s)) return false;
        const double minutes = double (t.upToLastOccurrenceOf (":", false, false).retainCharacters ("0123456789").getIntValue());
        seconds = (t.startsWithChar ('-') ? -1.0 : 1.0) * (minutes * 60.0 + std::abs (s));
        return true;
    }
    return parseNumber (t, seconds);
}
} // namespace

juce::String ToolBar::Binding::editText (double v) const { return format (v).upToFirstOccurrenceOf (" ", false, false); }

ToolBar::ToolBar (AppContext& c, ShellActions& a, ShellLayout& l) : ctx (c), actions (a), layout (l)
{
    for (const auto tool : allTools())
    {
        auto b = std::make_unique<IconButton> (iconForTool (tool));
        const auto command = commandForTool (tool);
        b->bind (ctx.commands, command);
        b->setTooltip (commandTooltip (command) + "\n" + toolHint (tool));
        addAndMakeVisible (*b);
        toolButtons.push_back (std::move (b));
    }

    for (int i = 0; i < 2; ++i)
    {
        wireField (fields[i], i);
        addAndMakeVisible (fields[i]);
    }

    const auto macro = [this] (IconButton& b, Command command, void (*show) (AppContext&, juce::Component*))
    {
        b.bind (ctx.commands, command);
        b.setFilled (true);
        b.onClick = [this, &b, show] { show (ctx, &b); };
        addAndMakeVisible (b);
    };
    macro (macroPitch, Command::CorrectPitchMacro, showCorrectPitchDialog);
    macro (macroTime, Command::QuantizeTimeMacro, showQuantizeTimeDialog);
    macro (macroLevel, Command::LevelingMacro, showLevelingDialog);

    pitchSnap.setTooltip ("Pitch snap: where notes land when they are dragged up or down");
    pitchSnap.onClick = [this] { showPitchSnapMenu(); };
    grid.setTooltip ("Time grid: where notes land when they are dragged left or right");
    grid.onClick = [this] { showGridMenu(); };
    addAndMakeVisible (pitchSnap);
    addAndMakeVisible (grid);

    pitchCurves.bind (ctx.commands, Command::TogglePitchCurves);
    reference.bind (ctx.commands, Command::ToggleReferenceTracks);
    chordLane.bind (ctx.commands, Command::ToggleChordLane);
    tempoLane.bind (ctx.commands, Command::ToggleTempoLane);
    follow.bind (ctx.commands, Command::ToggleFollowPlayhead);
    pitchCurves.setTooltip ("Show " + commandTooltip (Command::TogglePitchCurves));
    reference.setTooltip ("Show " + commandTooltip (Command::ToggleReferenceTracks) + "\nNotes of the tracks marked as reference, behind the track being edited");
    chordLane.setTooltip ("Show " + commandTooltip (Command::ToggleChordLane));
    tempoLane.setTooltip ("Show " + commandTooltip (Command::ToggleTempoLane));
    audition.setTooltip ("Play notes while editing them");
    audition.onClick = [this]
    {
        ctx.view.auditionOnEdit = ! ctx.view.auditionOnEdit;
        ctx.view.changed();
    };
    for (auto* b : { &pitchCurves, &reference, &chordLane, &tempoLane, &follow, &audition }) addAndMakeVisible (*b);

    ctx.session.addListener (this);
    ctx.view.addChangeListener (this);
    refresh();
}

ToolBar::~ToolBar()
{
    if (gestureTrack != 0) ctx.session.cancelGesture();
    ctx.view.removeChangeListener (this);
    ctx.session.removeListener (this);
}

// ---- value fields ----------------------------------------------------------------------------------

void ToolBar::rebuildBindings()
{
    bindingsTool = ctx.view.tool;
    bindingsAsTime = layout.positionAsTime;
    bindings[0].reset();
    bindings[1].reset();

    const auto document = [this]() -> const Document& { return ctx.session.document(); };
    const auto number = [] (const juce::String& text, double, double& target) { return parseNumber (text, target); };

    const auto scaled = [&] (const char* caption, const char* undo, const char* tip, float Note::* field, double scale, int decimals,
                             const char* unit, double perStep, bool showSign,
                             edit::EditResult (*adjust) (Track&, const edit::NoteIds&, float), bool pitchedOnly)
    {
        Binding b;
        b.caption = caption;
        b.undoName = undo;
        b.tooltip = tip;
        b.pitchedOnly = pitchedOnly;
        b.value = [field, scale] (const Track&, const Note& n) { return double (n.*field) * scale; };
        b.format = [decimals, unit, showSign] (double v)
        {
            return showSign ? signedText (v, decimals, unit) : plainText (v, decimals) + " " + unit;
        };
        b.parse = number;
        b.dragDelta = [perStep] (double steps) { return steps * perStep; };
        b.apply = [adjust, scale] (Document&, Track& t, const edit::NoteIds& ids, double delta) { return adjust (t, ids, float (delta / scale)); };
        return b;
    };

    switch (ctx.view.tool)
    {
        case Tool::Main:
        case Tool::Pitch:
        {
            Binding name;
            name.caption = "Note";
            name.undoName = "Change Pitch";
            name.tooltip = "Pitch of the selected notes. Drag for semitone steps, or click and type a note name such as A4 or C#3.";
            name.pitchedOnly = true;
            name.value = [document] (const Track&, const Note& n) { return double (edit::describePitch (n.pitch(), document().scale, document().tuning).midiNote); };
            name.format = [document] (double v) { return juce::String (edit::noteName (juce::roundToInt (v), document().scale)); };
            name.parse = [] (const juce::String& text, double current, double& target) { return parseNoteName (text, current, target); };
            name.dragDelta = [] (double steps) { return std::round (steps / 7.0); };
            name.apply = [] (Document& d, Track& t, const edit::NoteIds& ids, double delta) { return edit::movePitch (d, t, ids, delta); };
            bindings[0] = name;

            Binding cents;
            cents.caption = "Fine";
            cents.undoName = "Fine-Tune Pitch";
            cents.tooltip = "Deviation from the note in cents. Drag, or click and type a value.";
            cents.pitchedOnly = true;
            cents.value = [document] (const Track&, const Note& n) { return edit::describePitch (n.pitch(), document().scale, document().tuning).cents; };
            cents.format = [] (double v) { return juce::String (edit::formatCents (v)); };
            cents.parse = number;
            cents.dragDelta = [] (double steps) { return steps; };
            cents.apply = [] (Document& d, Track& t, const edit::NoteIds& ids, double delta) { return edit::movePitch (d, t, ids, delta / 100.0); };
            bindings[1] = cents;
            break;
        }
        case Tool::PitchModulation:
            bindings[0] = scaled ("Modulation", "Change Pitch Modulation", "Amount of vibrato and fast pitch movement. 100 % is as sung, 0 % is flat.",
                                  &Note::pitchModulation, 100.0, 0, "%", 1.0, false, edit::adjustPitchModulation, true);
            break;
        case Tool::PitchDrift:
            bindings[0] = scaled ("Drift", "Change Pitch Drift", "Amount of slow pitch drift inside the note. 100 % is as sung, 0 % is steady.",
                                  &Note::pitchDrift, 100.0, 0, "%", 1.0, false, edit::adjustPitchDrift, true);
            break;
        case Tool::Formant:
            bindings[0] = scaled ("Formants", "Shift Formants", "Formant shift in semitones.", &Note::formantShift, 1.0, 2, "st", 0.05, true,
                                  edit::adjustFormantShift, true);
            break;
        case Tool::Amplitude:
            bindings[0] = scaled ("Level", "Change Level", "Level of the selected notes in dB.", &Note::gainDb, 1.0, 1, "dB", 0.1, true, edit::adjustGain,
                                  false);
            break;
        case Tool::AttackSpeed:
            bindings[0] = scaled ("Attack", "Change Attack Speed", "Attack speed: positive is faster and harder, negative slower and softer.",
                                  &Note::attackSpeed, 100.0, 0, "%", 1.0, true, edit::adjustAttackSpeed, false);
            break;
        case Tool::Fade:
        {
            const auto fade = [&] (const char* caption, const char* undo, float Note::* field, edit::EditResult (*set) (Track&, const edit::NoteIds&, float))
            {
                Binding b;
                b.caption = caption;
                b.undoName = undo;
                b.tooltip = juce::String (caption) + " length in milliseconds.";
                b.value = [field] (const Track&, const Note& n) { return double (n.*field) * 1000.0; };
                b.format = [] (double v) { return juce::String (juce::roundToInt (v)) + " ms"; };
                b.parse = number;
                b.dragDelta = [] (double steps) { return steps * 2.0; };
                b.apply = [field, set] (Document&, Track& t, const edit::NoteIds& ids, double delta)
                {
                    edit::EditResult all;
                    for (const auto id : ids)
                        if (const auto* n = t.findNote (id)) all.merge (set (t, { id }, juce::jmax (0.0f, n->*field + float (delta / 1000.0))));
                    return all;
                };
                return b;
            };
            bindings[0] = fade ("Fade In", "Change Fade In", &Note::fadeIn, edit::setFadeIn);
            bindings[1] = fade ("Fade Out", "Change Fade Out", &Note::fadeOut, edit::setFadeOut);
            break;
        }
        case Tool::Timing:
        case Tool::TimeHandle:
        {
            const bool asTime = layout.positionAsTime;
            Binding start;
            start.caption = "Start";
            start.undoName = "Move Notes";
            start.tooltip = asTime ? "Start of the selection as time. Drag, or click and type a time."
                                   : "Start of the selection in bars and beats. Drag, or click and type a position such as 5.2.";
            start.perNote = false;
            start.value = [] (const Track&, const Note& n) { return n.start; };
            start.format = [document, asTime] (double v)
            {
                return juce::String (asTime ? edit::formatSeconds (v) : edit::formatBarBeat (document().tempo, v, true));
            };
            start.parse = [document, asTime] (const juce::String& text, double, double& target)
            {
                if (asTime) return parseTime (text, target);
                const auto position = edit::parseBarBeat (text.toStdString());
                if (! position) return false;
                target = edit::secondsOf (document().tempo, *position);
                return true;
            };
            start.dragDelta = [] (double steps) { return steps * 0.005; };
            start.apply = [] (Document& d, Track& t, const edit::NoteIds& ids, double delta) { return edit::moveNotes (d.tempo, t, ids, delta); };
            bindings[0] = start;

            Binding length;
            length.caption = "Length";
            length.undoName = "Stretch Notes";
            length.tooltip = "Length of the selection in seconds. Drag or type to stretch the notes; the start stays where it is.";
            length.perNote = false;
            length.value = [this] (const Track& t, const Note& n)
            {
                double s = 0.0, e = 0.0;
                return edit::selectionBounds (t, ctx.selectedNotes(), s, e) ? e - s : n.duration();
            };
            length.format = [] (double v) { return juce::String (v, 3) + " s"; };
            length.parse = number;
            length.dragDelta = [] (double steps) { return steps * 0.005; };
            length.apply = [] (Document&, Track& t, const edit::NoteIds& ids, double delta)
            {
                double s = 0.0, e = 0.0;
                if (! edit::selectionBounds (t, ids, s, e)) return edit::EditResult();
                return edit::stretchNotes (t, ids, edit::NoteEdge::End, juce::jmax (s + edit::kMinNoteDuration, e + delta));
            };
            bindings[1] = length;
            break;
        }
        case Tool::Separation:
        case Tool::Scroll:
        case Tool::Zoom: break;
    }
}

std::vector<const Note*> ToolBar::notesFor (const Binding& b) const
{
    std::vector<const Note*> notes;
    const auto* track = ctx.activeTrack();
    if (track == nullptr) return notes;
    const auto& selection = ctx.session.selection();
    if (selection.empty()) return notes;
    for (const auto& n : track->notes)
        if (selection.count (n.id) != 0 && (! b.pitchedOnly || n.kind == NoteKind::Pitched)) notes.push_back (&n);
    return notes;
}

void ToolBar::updateFields()
{
    if (bindingsTool != ctx.view.tool || bindingsAsTime != layout.positionAsTime || (! bindings[0] && ! bindings[1])) rebuildBindings();
    const auto* track = ctx.activeTrack();
    for (int i = 0; i < 2; ++i)
    {
        auto& field = fields[i];
        const auto& binding = bindings[i];
        if (! binding)
        {
            field.setCaption ({});
            field.setTooltip ({});
            field.setActive (false);
            continue;
        }
        field.setCaption (binding->caption);
        field.setTooltip (binding->tooltip);
        const auto notes = notesFor (*binding);
        if (track == nullptr || notes.empty())
        {
            if (! field.isBeingEdited()) field.setActive (false);
            continue;
        }
        const double first = binding->value (*track, *notes.front());
        bool mixed = false;
        if (binding->perNote)
            for (const auto* n : notes)
                if (std::abs (binding->value (*track, *n) - first) > 1.0e-4) mixed = true;
        field.setActive (true);
        // several notes with different values: say so, as the inspector does (a drag still moves them all together)
        field.setValueText (mixed ? juce::String ("mixed") : binding->format (first), mixed);
    }
}

void ToolBar::wireField (ValueField& field, int index)
{
    field.onDragStart = [this, index]
    {
        const auto& binding = bindings[index];
        const auto* track = ctx.activeTrack();
        if (! binding || track == nullptr) return;
        gestureNotes.clear();
        for (const auto* n : notesFor (*binding)) gestureNotes.push_back (n->id);
        if (gestureNotes.empty()) return;
        gestureTrack = track->id;
        ctx.session.beginGesture (binding->undoName);
    };
    field.onDrag = [this, index] (double steps)
    {
        const auto& binding = bindings[index];
        if (! binding || gestureTrack == 0) return;
        const double delta = binding->dragDelta (steps);
        ctx.session.updateGesture ([&] (Document& d)
        {
            if (auto* t = d.findTrack (gestureTrack)) binding->apply (d, *t, gestureNotes, delta);
            return RenderRanges();
        });
    };
    field.onDragEnd = [this]
    {
        if (gestureTrack == 0) return;
        gestureTrack = 0;
        ctx.session.endGesture();
        updateFields();
    };
    field.textForEditing = [this, index]
    {
        const auto& binding = bindings[index];
        const auto* track = ctx.activeTrack();
        if (! binding || track == nullptr) return juce::String();
        const auto notes = notesFor (*binding);
        return notes.empty() ? juce::String() : binding->editText (binding->value (*track, *notes.front()));
    };
    field.onTextEntered = [this, index] (const juce::String& text)
    {
        const auto& binding = bindings[index];
        const auto* track = ctx.activeTrack();
        if (! binding || track == nullptr) return;
        const auto notes = notesFor (*binding);
        if (notes.empty()) return;
        const double current = binding->value (*track, *notes.front());
        double target = current;
        if (! binding->parse (text, current, target))
        {
            actions.status ("\"" + text + "\" is not a value for " + binding->caption);
            return;
        }
        edit::NoteIds ids;
        for (const auto* n : notes) ids.push_back (n->id);
        const auto trackId = track->id;
        const double delta = target - current;
        actions.editDocument (binding->undoName, [&] (Document& d)
        {
            auto* t = d.findTrack (trackId);
            return t != nullptr ? binding->apply (d, *t, ids, delta) : edit::EditResult();
        });
    };
}

// ---- snap menus ------------------------------------------------------------------------------------

void ToolBar::showPitchSnapMenu()
{
    juce::PopupMenu m;
    // The chord mode lives in the note editor's state next to the session's setting, so go through its helpers.
    const auto current = noteeditor::pitchSnapMode (ctx);
    const auto add = [&] (const char* name, edit::PitchSnap mode)
    {
        m.addItem (name, true, current == mode, [this, mode]
        {
            noteeditor::setPitchSnapMode (ctx, mode);
            refresh();
        });
    };
    m.addSectionHeader ("Pitch snap");
    add ("No Snap", edit::PitchSnap::Off);
    add ("Semitones", edit::PitchSnap::Semitone);
    add ("Scale Notes", edit::PitchSnap::Scale);
    add ("Chord Tones", edit::PitchSnap::ChordTones);
    m.addSeparator();
    juce::PopupMenu::Item item (commandName (Command::EditScale));
    item.itemID = 1;
    item.shortcutKeyDescription = shortcutText (Command::EditScale);
    item.action = [this] { showScaleEditor (ctx, &pitchSnap); };
    m.addItem (std::move (item));
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (pitchSnap).withMinimumWidth (pitchSnap.getWidth()));
}

void ToolBar::showGridMenu()
{
    juce::PopupMenu m;
    const auto snap = ctx.session.snap();
    const auto set = [this] (std::function<void (SnapSettings&)> change)
    {
        return [this, change]
        {
            auto s = ctx.session.snap();
            change (s);
            ctx.session.setSnap (s);
        };
    };
    m.addSectionHeader ("Time grid");
    m.addItem ("Snap to Grid", true, snap.timeSnap, set ([] (SnapSettings& s) { s.timeSnap = ! s.timeSnap; }));
    m.addSeparator();
    m.addItem ("Follow Zoom", true, snap.gridBeats == 0.0, set ([] (SnapSettings& s) { s.gridBeats = 0.0; }));
    for (const int division : { 1, 2, 4, 8, 16, 32, 64 })
    {
        const double beats = 4.0 / double (division);
        m.addItem ("1/" + juce::String (division), true, std::abs (snap.gridBeats - beats) < 1.0e-9, set ([beats] (SnapSettings& s) { s.gridBeats = beats; }));
    }
    m.addSeparator();
    m.addItem ("Triplets", true, snap.gridTriplets, set ([] (SnapSettings& s) { s.gridTriplets = ! s.gridTriplets; }));
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (grid).withMinimumWidth (grid.getWidth()));
}

// ---- state and layout ------------------------------------------------------------------------------

void ToolBar::refresh()
{
    for (auto& b : toolButtons) b->refresh();
    for (auto* b : { &macroPitch, &macroTime, &macroLevel, &pitchCurves, &reference, &chordLane, &tempoLane, &follow }) b->refresh();
    audition.setToggleState (ctx.view.auditionOnEdit, juce::dontSendNotification);

    const auto& snap = ctx.session.snap();
    const auto pitchMode = noteeditor::pitchSnapMode (ctx);
    pitchSnap.setText (pitchMode == edit::PitchSnap::Off ? "No Snap"
                       : pitchMode == edit::PitchSnap::Scale ? "Scale"
                       : pitchMode == edit::PitchSnap::Semitone ? "Semitones" : "Chord");
    pitchSnap.setDimmed (snap.pitchSnap == PitchSnap::Off);
    juce::String gridText = "Off";
    if (snap.timeSnap)
    {
        gridText = snap.gridBeats > 0.0 ? "1/" + juce::String (juce::roundToInt (4.0 / snap.gridBeats)) : juce::String ("Auto");
        if (snap.gridTriplets) gridText << "T";
    }
    grid.setText (gridText);
    grid.setDimmed (! snap.timeSnap);
    updateFields();
}

void ToolBar::paint (juce::Graphics& g)
{
    g.fillAll (theme::panel);
    drawHairline (g, getLocalBounds().removeFromBottom (1), false);
    g.setColour (theme::outline);
    for (const int x : separators) g.fillRect (x, 10, 1, getHeight() - 21);
}

void ToolBar::resized()
{
    separators.clear();
    auto r = getLocalBounds().reduced (10, 0);
    r.removeFromBottom (1);
    constexpr int h = 26;
    const auto place = [] (juce::Rectangle<int> slot) { return slot.withSizeKeepingCentre (slot.getWidth(), h); };
    const auto separator = [this] (juce::Rectangle<int>& area, bool fromRight, int width = 11)
    {
        const auto gap = fromRight ? area.removeFromRight (width) : area.removeFromLeft (width);
        separators.push_back (gap.getCentreX());
    };

    // right: view toggles, grid, pitch snap
    for (auto* b : { &audition, &follow, &tempoLane, &chordLane, &reference, &pitchCurves }) b->setBounds (place (r.removeFromRight (27)));
    separator (r, true);
    grid.setBounds (place (r.removeFromRight (82)));
    r.removeFromRight (4);
    pitchSnap.setBounds (place (r.removeFromRight (112)));
    r.removeFromRight (8);

    // left: tools in groups
    const auto& tools = allTools();
    for (std::size_t i = 0; i < toolButtons.size(); ++i)
    {
        const auto tool = tools[i];
        if (tool == Tool::Pitch || tool == Tool::Amplitude || tool == Tool::Timing || tool == Tool::Scroll) separator (r, false, 9);
        toolButtons[i]->setBounds (place (r.removeFromLeft (27)));
    }
    separator (r, false, 15);

    // value fields take what is left (within limits), then the macros
    const int macros = 3 * 28 + 2 * 3;
    const int fieldWidth = juce::jlimit (60, 132, (r.getWidth() - macros - 14 - 4) / 2);
    fields[0].setBounds (place (r.removeFromLeft (fieldWidth)));
    r.removeFromLeft (4);
    fields[1].setBounds (place (r.removeFromLeft (fieldWidth)));
    separator (r, false, 15);
    for (auto* b : { &macroPitch, &macroTime, &macroLevel })
    {
        b->setBounds (place (r.removeFromLeft (28)));
        r.removeFromLeft (3);
    }
}
} // namespace vm::ui
