#include "TopBar.h"
#include "UI/Panels/Dialogs.h"
#include "UI/Shell/VmLookAndFeel.h"

namespace vm::ui
{
// ---- Readout ---------------------------------------------------------------------------------------

Readout::Readout (const juce::String& c, bool monospaced) : juce::Button (c), caption (c), mono (monospaced)
{
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);
}

void Readout::setCaption (const juce::String& c)
{
    if (caption == c) return;
    caption = c;
    repaint();
}

void Readout::setValue (const juce::String& v)
{
    if (value == v) return;
    value = v;
    repaint();
}

void Readout::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto r = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (theme::window);
    g.fillRoundedRectangle (r, theme::corner);
    if (highlighted || down)
    {
        g.setColour (down ? theme::accentDeep : theme::controlActive);
        g.drawRoundedRectangle (r.reduced (0.5f), theme::corner, 1.0f);
    }
    auto content = r.reduced (9.0f, 0.0f);
    const auto captionFont = theme::font (9.5f, true);
    const float captionWidth = VmLookAndFeel::textWidth (captionFont, caption) + 8.0f;
    if (content.getWidth() > captionWidth + 56.0f)
    {
        g.setFont (captionFont);
        g.setColour (theme::textFaint);
        g.drawText (caption, content.removeFromLeft (captionWidth), juce::Justification::centredLeft, false);
    }
    g.setFont (mono ? theme::monoFont (14.5f) : theme::font (13.0f));
    g.setColour (theme::text);
    g.drawText (value, content, juce::Justification::centredRight, true);
}

// ---- MasterSection ---------------------------------------------------------------------------------

MasterSection::MasterSection (AppContext& c) : ctx (c)
{
    slider.setSliderStyle (juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    slider.setRange (-60.0, 6.0, 0.1);
    slider.setSkewFactorFromMidPoint (-12.0);
    slider.setDoubleClickReturnValue (true, 0.0);
    slider.setPopupDisplayEnabled (true, false, nullptr);
    slider.setTextValueSuffix (" dB");
    slider.setWantsKeyboardFocus (false);
    slider.setMouseClickGrabsKeyboardFocus (false);
    // A click must not change the level (it used to jump to where it landed, e.g. -60 dB): only a drag moves
    // it, relative to where it was.
    slider.setSliderSnapsToMousePosition (false);
    slider.setValue (ctx.engine.masterGainDb(), juce::dontSendNotification);
    // While dragging the level follows at once; the whole drag (or a double-click reset) becomes one undo step
    // when it ends. JUCE reports every wheel notch as a drag of its own, so wheel changes are committed in tick()
    // once the wheel has rested for a moment: a wheel gesture is one undo step too.
    slider.onDragStart = [this] { dragging = true; };
    slider.onDragEnd = [this]
    {
        dragging = false;
        if (slider.inWheel)
        {
            commitPending = true;
            lastChangeMs = juce::Time::getMillisecondCounter();
        }
        else commit();
    };
    slider.onValueChange = [this]
    {
        ctx.engine.setMasterGainDb (float (slider.getValue()));
        if (! dragging)
        {
            commitPending = true;
            lastChangeMs = juce::Time::getMillisecondCounter();
        }
    };
    slider.setTooltip ("Master level. Drag to change, double-click to reset to 0 dB.");
    addAndMakeVisible (slider);
    setTooltip ("Output level");
}

MasterSection::~MasterSection()
{
    // The slider may report the end of a drag while it is being destroyed (or never): commit here instead, so closing
    // the editor during a drag or within the wheel's rest time still records the step. The engine outlives the editor.
    slider.onDragStart = nullptr;
    slider.onDragEnd = nullptr;
    slider.onValueChange = nullptr;
    if (dragging || commitPending) commit();
}

void MasterSection::commit()
{
    dragging = false;
    commitPending = false;
    ctx.engine.commitPendingMasterGainDb(); // the level playing now; nothing if it is already the document's
}

void MasterSection::documentChanged (const DocumentChange& change)
{
    // Committing the slider's value later would re-apply what was undone (and clear the redo stack).
    if (change.masterLevelChanged || change.kind == DocumentChange::Kind::Reset) commitPending = false;
}

void MasterSection::resized()
{
    auto r = getLocalBounds();
    iconArea = r.removeFromLeft (22);
    meterArea = r.removeFromRight (juce::jlimit (30, 56, r.getWidth() / 3)).reduced (0, 4);
    r.removeFromRight (6);
    slider.setBounds (r);
}

void MasterSection::tick()
{
    if (commitPending && ! dragging && juce::Time::getMillisecondCounter() - lastChangeMs > 400) commit();
    if (! dragging && ! commitPending && ! slider.isMouseButtonDown() && std::abs (slider.getValue() - double (ctx.engine.masterGainDb())) > 0.05)
        slider.setValue (ctx.engine.masterGainDb(), juce::dontSendNotification);

    const auto levels = ctx.engine.outputLevels (true);
    const float in[2] { levels.peakLeft, levels.peakRight };
    bool changed = false;
    for (int ch = 0; ch < 2; ++ch)
    {
        const float before = shown[ch], beforeHeld = held[ch];
        shown[ch] = juce::jmax (in[ch], shown[ch] * 0.78f);
        if (shown[ch] < 1.0e-4f) shown[ch] = 0.0f;
        held[ch] = in[ch] >= held[ch] ? in[ch] : held[ch] * 0.985f;
        if (held[ch] < 1.0e-4f) held[ch] = 0.0f;
        changed = changed || before != shown[ch] || beforeHeld != held[ch];
    }
    if (in[0] > 1.0f || in[1] > 1.0f)
    {
        clipHold = 45;
        changed = true;
    }
    else if (clipHold > 0)
    {
        --clipHold;
        changed = changed || clipHold == 0;
    }
    if (changed) repaint (meterArea);
}

void MasterSection::paint (juce::Graphics& g)
{
    drawIcon (g, Icon::Speaker, iconArea.toFloat().withSizeKeepingCentre (17.0f, 17.0f), theme::textDim);

    const auto toProportion = [] (float gain)
    {
        const float db = float (gainToDb (double (gain)));
        return juce::jlimit (0.0f, 1.0f, (db + 54.0f) / 54.0f);
    };
    const auto area = meterArea.toFloat();
    const float barHeight = 3.0f, gapBetween = 3.0f;
    const float top = area.getCentreY() - (barHeight * 2.0f + gapBetween) * 0.5f;
    for (int ch = 0; ch < 2; ++ch)
    {
        const auto bar = juce::Rectangle<float> (area.getX(), top + float (ch) * (barHeight + gapBetween), area.getWidth(), barHeight);
        g.setColour (theme::control);
        g.fillRoundedRectangle (bar, 1.5f);
        const float level = toProportion (shown[ch]);
        if (level > 0.0f)
        {
            const bool hot = shown[ch] > 0.89f; // above about -1 dB
            g.setColour (clipHold > 0 ? theme::danger : (hot ? theme::warn : theme::accent));
            g.fillRoundedRectangle (bar.withWidth (juce::jmax (barHeight, bar.getWidth() * level)), 1.5f);
        }
        const float peak = toProportion (held[ch]);
        if (peak > 0.02f)
        {
            g.setColour (clipHold > 0 ? theme::danger : theme::text.withAlpha (0.8f));
            g.fillRect (juce::Rectangle<float> (bar.getX() + juce::jmin (bar.getWidth() - 1.5f, bar.getWidth() * peak), bar.getY(), 1.5f, barHeight));
        }
    }
}

// ---- ActivityIndicator -----------------------------------------------------------------------------

ActivityIndicator::ActivityIndicator (AppContext& c) : ctx (c) { setTooltip ("Idle"); }

void ActivityIndicator::tick()
{
    const bool analysing = ctx.engine.isAnalysing(), exporting = ctx.engine.isExporting();
    const int pending = ctx.engine.pendingRenderWork();
    const bool nowBusy = analysing || exporting || pending > 0;
    if (nowBusy)
    {
        phase = std::fmod (phase + 0.22f, juce::MathConstants<float>::twoPi);
        juce::String tip;
        if (analysing)
        {
            const auto jobs = ctx.engine.jobs();
            if (! jobs.empty())
                tip = (jobs.front().stage == JobInfo::Stage::Loading ? "Loading " : "Analysing ") + jobs.front().name + " ("
                      + juce::String (juce::roundToInt (jobs.front().progress * 100.0f)) + " %)";
        }
        else if (exporting) tip = "Exporting (" + juce::String (juce::roundToInt (ctx.engine.exportProgress() * 100.0f)) + " %)";
        else tip = "Rendering edits";
        setTooltip (tip);
        repaint();
    }
    else if (busy)
    {
        setTooltip ("Idle: playback matches the edits");
        repaint();
    }
    busy = nowBusy;
}

void ActivityIndicator::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat().withSizeKeepingCentre (14.0f, 14.0f);
    g.setColour (theme::control);
    g.drawEllipse (r, 2.0f);
    if (! busy) return;
    juce::Path arc;
    arc.addCentredArc (r.getCentreX(), r.getCentreY(), r.getWidth() * 0.5f, r.getHeight() * 0.5f, 0.0f, phase, phase + 2.2f, true);
    g.setColour (theme::accent);
    g.strokePath (arc, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// ---- TransferButton --------------------------------------------------------------------------------

TransferButton::TransferButton (AppContext& c) : juce::Button ("Transfer"), ctx (c)
{
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);
    onClick = [this] { ctx.commands.perform (Command::ToggleTransfer); };
    tick();
}

void TransferButton::tick()
{
    const int now = ctx.engine.isRecording() ? 2 : (ctx.engine.isTransferArmed() ? 1 : 0);
    if (now != state)
    {
        state = now;
        repaint();
    }
    const auto keys = shortcutText (Command::ToggleTransfer);
    const auto suffix = keys.isEmpty() ? juce::String() : "  (" + keys + ")";
    setTooltip (state == 2 ? "Recording the host's audio. Stop the host to finish; the passage is then analysed."
                           : state == 1 ? "Armed: start playback in the host to record the passage. It disarms when the host stops. Click to disarm." + suffix
                                        : "Arm the transfer, then play the passage in your host: VibeMelo records it and turns it into notes." + suffix);
    if (state == 1)
    {
        blink = std::fmod (blink + 0.12f, juce::MathConstants<float>::twoPi);
        repaint();
    }
}

void TransferButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto r = getLocalBounds().toFloat().reduced (1.0f);
    if (state == 2) g.setColour (theme::record);
    else g.setColour (down ? theme::controlActive : (highlighted ? theme::controlHover : theme::control));
    g.fillRoundedRectangle (r, theme::corner);
    if (state == 1)
    {
        g.setColour (theme::record.withAlpha (0.9f));
        g.drawRoundedRectangle (r.reduced (0.5f), theme::corner, 1.0f);
    }

    auto content = r;
    const auto dot = content.removeFromLeft (r.getHeight()).withSizeKeepingCentre (9.0f, 9.0f).translated (3.0f, 0.0f);
    const float pulse = state == 1 ? 0.45f + 0.55f * (0.5f + 0.5f * std::sin (blink)) : 1.0f;
    g.setColour (state == 2 ? theme::text : theme::record.withAlpha (pulse));
    g.fillEllipse (dot);
    g.setColour (theme::text);
    g.setFont (theme::font (12.5f, state == 2));
    g.drawText (state == 2 ? "Recording" : (state == 1 ? "Armed" : "Transfer"), content.withTrimmedRight (8.0f), juce::Justification::centredLeft, false);
}

// ---- TopBar ----------------------------------------------------------------------------------------

TopBar::TopBar (AppContext& c, ShellActions& a, ShellLayout& l) : ctx (c), layout (l), master (c), activity (c)
{
    toStart.bind (ctx.commands, Command::GoToStart);
    play.bind (ctx.commands, Command::PlayStop);
    play.setIconSize (20.0f);
    cycle.bind (ctx.commands, Command::ToggleCycle);
    undo.bind (ctx.commands, Command::Undo);
    redo.bind (ctx.commands, Command::Redo);
    trackListToggle.bind (ctx.commands, Command::ToggleTrackList);
    inspectorToggle.bind (ctx.commands, Command::ToggleInspector);
    for (auto* b : { &toStart, &play, &cycle, &undo, &redo, &trackListToggle, &inspectorToggle }) addAndMakeVisible (*b);

    position.setTooltip ("Playback position. Click to switch between bars and time.");
    position.onClick = [this]
    {
        layout.positionAsTime = ! layout.positionAsTime;
        shownPosition = -1.0e9;
        updatePosition();
        if (onLayoutChanged) onLayoutChanged();
    };
    tempo.setTooltip (commandTooltip (Command::EditTempo));
    tempo.onClick = [this] { showTempoDialog (ctx, &tempo); };
    key.setTooltip (commandTooltip (Command::EditScale));
    key.onClick = [this] { showScaleEditor (ctx, &key); };
    for (auto* r : { &position, &tempo, &key }) addAndMakeVisible (*r);

    addAndMakeVisible (master);
    addAndMakeVisible (activity);

    if (ctx.standalone)
    {
        importButton.bind (ctx.commands, Command::ImportAudio);
        exportButton.bind (ctx.commands, Command::ExportAudio);
        exportButton.onClick = [this] { showExportDialog (ctx, &exportButton); };
        addAndMakeVisible (importButton);
        addAndMakeVisible (exportButton);
    }
    else
    {
        transfer = std::make_unique<TransferButton> (ctx);
        addAndMakeVisible (*transfer);
    }

    ctx.session.addListener (this);
    ctx.view.addChangeListener (this);
    refresh();
    startTimerHz (30);
}

TopBar::~TopBar()
{
    ctx.view.removeChangeListener (this);
    ctx.session.removeListener (this);
}

void TopBar::refresh()
{
    for (auto* b : { &toStart, &play, &cycle, &undo, &redo, &trackListToggle, &inspectorToggle, &importButton, &exportButton }) b->refresh();
    play.setIcon (ctx.engine.isPlaying() ? Icon::Stop : Icon::Play);
    // Play / Stop is disabled while a host does not run the plugin (Space then starts the host): say why
    const bool waitsForHost = ctx.engine.isHosted() && ! ctx.engine.canPlayLocally() && ! ctx.session.document().tracks.empty();
    play.setTooltip (waitsForHost ? juce::String (ctx.engine.isHostPlaying() ? "The host is playing: stop it there"
                                                                           : "The host is not running VibeMelo while it is stopped: start playback in the host to hear the edits")
                                  : commandTooltip (Command::PlayStop));

    const auto withKeys = [] (const juce::String& text, Command c)
    {
        const auto keys = shortcutText (c);
        return keys.isEmpty() ? text : text + "  (" + keys + ")";
    };
    const auto undoName = ctx.session.undoName(), redoName = ctx.session.redoName();
    undo.setTooltip (withKeys (undoName.isEmpty() ? juce::String ("Undo") : "Undo " + undoName, Command::Undo));
    redo.setTooltip (withKeys (redoName.isEmpty() ? juce::String ("Redo") : "Redo " + redoName, Command::Redo));

    key.setValue (juce::String (edit::keyName (ctx.session.document().scale)));
    shownPosition = -1.0e9;
    updatePosition();
}

void TopBar::updatePosition()
{
    const double seconds = ctx.engine.position();
    if (std::abs (seconds - shownPosition) < 1.0e-4) return;
    shownPosition = seconds;
    const auto& map = ctx.session.document().tempo;
    position.setCaption (layout.positionAsTime ? "TIME" : "BAR");
    position.setValue (juce::String (layout.positionAsTime ? edit::formatSeconds (seconds) : edit::formatBarBeat (map, seconds, true)));

    const double beat = map.beatAtSeconds (juce::jmax (0.0, seconds));
    const double bpm = map.bpmAtBeat (beat);
    const auto signature = edit::signatureAtBar (map, edit::barAtBeat (map, beat));
    auto bpmText = juce::String (bpm, 2);
    if (bpmText.endsWith (".00")) bpmText = bpmText.dropLastCharacters (3);
    tempo.setValue (bpmText + " bpm   " + juce::String (signature.numerator) + "/" + juce::String (signature.denominator));
}

void TopBar::timerCallback()
{
    updatePosition();
    master.tick();
    activity.tick();
    if (transfer != nullptr) transfer->tick();
}

void TopBar::paint (juce::Graphics& g)
{
    g.fillAll (theme::panel);
    drawHairline (g, getLocalBounds().removeFromBottom (1), false);

    // wordmark: a note with its pitch curve, then the name
    auto w = wordmarkArea.toFloat();
    const auto mark = w.removeFromLeft (26.0f).withSizeKeepingCentre (24.0f, 24.0f);
    {
        juce::Path blob;
        const float x1 = mark.getX() + 1.0f, x2 = mark.getRight() - 1.0f, cy = mark.getCentreY(), h = 9.0f, width = x2 - x1;
        blob.startNewSubPath (x1, cy);
        blob.cubicTo (x1 + width * 0.3f, cy - h, x2 - width * 0.3f, cy - h, x2, cy);
        blob.cubicTo (x2 - width * 0.3f, cy + h, x1 + width * 0.3f, cy + h, x1, cy);
        blob.closeSubPath();
        g.setGradientFill (juce::ColourGradient (theme::noteFillLight, mark.getX(), mark.getY() + 5.0f, theme::accentDeep, mark.getX(), mark.getBottom() - 4.0f, false));
        g.fillPath (blob);
        // the pitch line of a sung note: three even waves through the blob
        juce::Path curve;
        const float left = x1 + 4.0f, step = (width - 8.0f) / 6.0f, amp = 3.4f;
        curve.startNewSubPath (left, cy);
        for (int i = 0; i < 6; ++i)
        {
            const float x = left + step * float (i), dir = (i % 2 == 0) ? -1.0f : 1.0f;
            curve.cubicTo (x + step * 0.35f, cy + dir * amp, x + step * 0.65f, cy + dir * amp, x + step, cy);
        }
        g.setColour (theme::window.withAlpha (0.85f));
        g.strokePath (curve, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    w.removeFromLeft (7.0f);
    const auto font = theme::font (16.0f, true);
    g.setFont (font);
    const float vibe = VmLookAndFeel::textWidth (font, "Vibe");
    g.setColour (theme::text);
    g.drawText ("Vibe", w.removeFromLeft (vibe), juce::Justification::centredLeft, false);
    g.setColour (theme::accent);
    g.drawText ("Melo", w, juce::Justification::centredLeft, false);

    g.setColour (theme::outline);
    for (const int x : separators) g.fillRect (x, 12, 1, getHeight() - 24);
}

void TopBar::resized()
{
    separators.clear();
    auto r = getLocalBounds().reduced (12, 0);
    r.removeFromBottom (1);
    constexpr int h = 28;
    const auto place = [] (juce::Rectangle<int> slot) { return slot.withSizeKeepingCentre (slot.getWidth(), h); };
    const auto separator = [this] (juce::Rectangle<int>& area, bool fromRight)
    {
        const auto gap = fromRight ? area.removeFromRight (15) : area.removeFromLeft (15);
        separators.push_back (gap.getCentreX());
    };

    wordmarkArea = r.removeFromLeft (108);
    r.removeFromLeft (10);

    // right side first: it keeps its size, the read-outs on the left absorb a narrow window
    inspectorToggle.setBounds (place (r.removeFromRight (30)));
    trackListToggle.setBounds (place (r.removeFromRight (30)));
    separator (r, true);
    if (transfer != nullptr) transfer->setBounds (place (r.removeFromRight (108)));
    else
    {
        exportButton.setBounds (place (r.removeFromRight (30)));
        importButton.setBounds (place (r.removeFromRight (30)));
    }
    separator (r, true);
    redo.setBounds (place (r.removeFromRight (30)));
    undo.setBounds (place (r.removeFromRight (30)));
    separator (r, true);

    separator (r, false);
    toStart.setBounds (place (r.removeFromLeft (32)));
    play.setBounds (place (r.removeFromLeft (36)));
    cycle.setBounds (place (r.removeFromLeft (32)));
    r.removeFromLeft (10);

    // what is left is shared by position, tempo, key (left) and master + activity (right)
    const int available = r.getWidth();
    const int masterWidth = juce::jlimit (120, 176, available - 440);
    activity.setBounds (r.removeFromRight (20).withSizeKeepingCentre (20, 20));
    r.removeFromRight (6);
    master.setBounds (place (r.removeFromRight (masterWidth)));
    r.removeFromRight (10);

    const int readouts = juce::jmax (0, r.getWidth());
    const int positionWidth = juce::jlimit (96, 132, readouts * 32 / 100);
    const int tempoWidth = juce::jlimit (110, 176, readouts * 40 / 100);
    position.setBounds (place (r.removeFromLeft (positionWidth)));
    r.removeFromLeft (6);
    tempo.setBounds (place (r.removeFromLeft (tempoWidth)));
    r.removeFromLeft (6);
    key.setBounds (place (r.removeFromLeft (juce::jlimit (0, 132, r.getWidth()))));
}
} // namespace vm::ui
