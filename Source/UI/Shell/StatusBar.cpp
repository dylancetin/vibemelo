#include "StatusBar.h"
#include "UI/Shell/VmLookAndFeel.h"

namespace vm::ui
{
StatusBar::StatusBar (AppContext& c) : ctx (c)
{
    ctx.session.addListener (this);
    ctx.view.addChangeListener (this);
    seenPlayRefusals = ctx.engine.localPlayRefusals();
    seenTransfers = ctx.engine.lastTransferNotice().serial;
    seenArmedBounces = ctx.engine.armedOfflineBounceBlocks();
    update();
    startTimerHz (4);
}

StatusBar::~StatusBar()
{
    ctx.view.removeChangeListener (this);
    ctx.session.removeListener (this);
}

void StatusBar::showMessage (const juce::String& text, int ticks)
{
    message = text;
    messageTicks = ticks; // 4 per second
    repaint();
}

void StatusBar::timerCallback()
{
    if (messageTicks > 0 && --messageTicks == 0)
    {
        message.clear();
        repaint();
    }

    if (const auto refusals = ctx.engine.localPlayRefusals(); refusals != seenPlayRefusals)
    {
        seenPlayRefusals = refusals;
        showMessage ("The host is not running VibeMelo while it is stopped: start playback in the host to hear the edits");
    }
    if (const auto bounces = ctx.engine.armedOfflineBounceBlocks(); bounces != seenArmedBounces)
    {
        seenArmedBounces = bounces;
        // shown again at each poll while the bounce runs, so it stays up for a while after it
        showMessage ("Offline bounce isn't recorded. Use real-time playback (or a real-time bounce) to transfer.", 40);
    }
    if (const auto notice = ctx.engine.lastTransferNotice(); notice.serial != seenTransfers)
    {
        seenTransfers = notice.serial;
        if (notice.replacedEditedNotes > 0)
            showMessage ("The transfer recorded over " + juce::String (notice.replacedEditedNotes)
                         + (notice.replacedEditedNotes == 1 ? " edited note" : " edited notes") + ". Undo brings the edits back.");
    }
    update();
}

void StatusBar::update()
{
    juce::String newActivity;
    const auto jobs = ctx.engine.jobs();
    if (! jobs.empty())
    {
        const auto& job = jobs.front();
        newActivity = (job.stage == JobInfo::Stage::Loading ? "Loading " : (job.stage == JobInfo::Stage::Queued ? "Waiting: " : "Analysing ")) + job.name;
        if (job.stage != JobInfo::Stage::Queued) newActivity << "  " << juce::roundToInt (job.progress * 100.0f) << " %";
        if (jobs.size() > 1) newActivity << "  (+" << int (jobs.size()) - 1 << ")";
    }
    else if (ctx.engine.isExporting()) newActivity = "Exporting  " + juce::String (juce::roundToInt (ctx.engine.exportProgress() * 100.0f)) + " %";
    else if (ctx.engine.isRecording()) newActivity = "Recording from the host";
    else if (ctx.engine.pendingRenderWork() > 0) newActivity = "Rendering edits";
    const bool busy = newActivity.isNotEmpty();
    if (! busy && ! ctx.session.document().tracks.empty()) newActivity = "Ready";

    juce::String newSelection;
    if (const auto* track = ctx.activeTrack())
    {
        int selected = 0;
        for (const auto id : ctx.session.selection())
            if (track->findNote (id) != nullptr) ++selected;
        const int total = int (track->notes.size());
        newSelection = selected > 0 ? juce::String (selected) + " of " + juce::String (total) + (total == 1 ? " note selected" : " notes selected")
                                    : juce::String (total) + (total == 1 ? " note" : " notes");
    }

    juce::String newFormat;
    if (const auto* track = ctx.activeTrack())
        if (track->audio != nullptr)
            newFormat = juce::String (track->audio->sampleRate / 1000.0, 1) + " kHz  " + (track->audio->numChannels() == 1 ? "mono" : "stereo");

    const auto newHint = toolName (ctx.view.tool) + ":  " + toolHint (ctx.view.tool);
    if (newActivity != activity || newSelection != selection || newFormat != format || newHint != hint || busy != activityBusy)
    {
        activity = newActivity;
        selection = newSelection;
        format = newFormat;
        hint = newHint;
        activityBusy = busy;
        repaint();
    }
}

void StatusBar::paint (juce::Graphics& g)
{
    g.fillAll (theme::panel);
    drawHairline (g, getLocalBounds().removeFromTop (1), false);
    auto r = getLocalBounds().withTrimmedTop (1).reduced (12, 0);
    const auto font = theme::font (11.5f);
    g.setFont (font);

    int drawn = 0;
    const auto segment = [&] (const juce::String& text, juce::Colour colour)
    {
        if (text.isEmpty()) return;
        const int w = int (std::ceil (VmLookAndFeel::textWidth (font, text)));
        if (w + 40 > r.getWidth()) return;
        if (drawn > 0)
        {
            const auto gap = r.removeFromRight (21);
            g.setColour (theme::outline.brighter (0.15f));
            g.fillRect (gap.getCentreX(), gap.getY() + 7, 1, gap.getHeight() - 14);
        }
        g.setColour (colour);
        g.drawText (text, r.removeFromRight (w), juce::Justification::centredRight, false);
        ++drawn;
    };
    segment (format, theme::textFaint);
    segment (selection, theme::textDim);
    segment (activity, activityBusy ? theme::accent : theme::textFaint);

    r.removeFromRight (16);
    const bool showingMessage = message.isNotEmpty();
    g.setColour (showingMessage ? theme::text : theme::textFaint);
    g.drawText (showingMessage ? message : hint, r, juce::Justification::centredLeft, true);
}

// ---- HostMismatchNotice ------------------------------------------------------------------------------

HostMismatchNotice::HostMismatchNotice (AppContext& c) : ctx (c), close (Icon::None, juce::String::fromUTF8 ("\xc3\x97"))
{
    transferAgain.setText ("Transfer Again");
    transferAgain.setFilled (true);
    transferAgain.setTooltip ("Arms the transfer: play the moved region in the host to record it where it is now");
    transferAgain.onClick = [this]
    {
        ctx.engine.setTransferArmed (true);
        dismiss();
    };
    playAnyway.setText ("Play Edits Anyway");
    playAnyway.setFilled (true);
    playAnyway.setTooltip ("Plays the edits where they were transferred, whatever the host plays there (until the project is loaded again). "
                            "The edits play only where the host runs the plugin: some hosts (e.g. Logic) skip a track where it has "
                            "no region, so at a moved region's old place they play only shortly before its new place.");
    playAnyway.onClick = [this]
    {
        ctx.engine.setHostMatchCheck (false);
        dismiss();
    };
    close.setTooltip ("Hide this notice");
    close.onClick = [this] { dismiss(); };
    for (auto* b : { &transferAgain, &playAnyway, &close }) addAndMakeVisible (*b);
    setVisible (false);
    if (! ctx.standalone) startTimerHz (4); // (also shows a mismatch found while the editor was closed)
}

void HostMismatchNotice::timerCallback()
{
    const auto pending = ctx.engine.pendingHostMismatchPlace();
    if (! pending.has_value())
    {
        if (isVisible()) hide(); // (the check was switched off)
        return;
    }
    const auto time = [] (double seconds)
    {
        const auto tenths = (std::int64_t) std::llround (juce::jmax (0.0, seconds) * 10.0);
        const auto minutes = tenths / 600;
        return juce::String (minutes) + ":" + juce::String (double (tenths - minutes * 600) / 10.0, 1).paddedLeft ('0', 4);
    };
    // A region heard somewhere else: its edits stay where it was transferred, and playing them anyway changes
    // nothing where it is heard now.
    // Several places (e.g. the host stretches the track's audio, R3-06): a summary from the earliest.
    const bool several = pending->places > 1;
    const bool heardElsewhere = ! several && pending->heardAtSeconds >= 0.0;
    const auto newText = several
                             ? "The host plays other audio than was transferred at " + juce::String (pending->places)
                                   + " places, the first at " + time (pending->firstAtSeconds)
                                   + " (moved regions, or audio stretched in the host?). They play unedited."
                         : heardElsewhere
                             ? "The host plays the audio transferred at " + time (pending->atSeconds) + " at "
                                   + time (pending->heardAtSeconds) + " (moved or copied region?). It plays unedited there."
                             : "The host plays other audio at " + time (pending->atSeconds)
                                   + " than was transferred (moved region?). It plays unedited there.";
    if (newText != text)
    {
        text = newText;
        playAnyway.setVisible (! heardElsewhere);
        resized();
        repaint();
    }
    if (! isVisible())
    {
        setVisible (true);
        if (onVisibilityChanged) onVisibilityChanged();
    }
}

void HostMismatchNotice::dismiss()
{
    ctx.engine.acknowledgeHostMismatch();
    hide();
}

void HostMismatchNotice::hide()
{
    setVisible (false);
    if (onVisibilityChanged) onVisibilityChanged();
}

void HostMismatchNotice::resized()
{
    auto r = getLocalBounds().reduced (6, 5);
    close.setBounds (r.removeFromRight (r.getHeight()));
    r.removeFromRight (4);
    if (playAnyway.isVisible())
    {
        playAnyway.setBounds (r.removeFromRight (playAnyway.idealWidth (r.getHeight())));
        r.removeFromRight (6);
    }
    transferAgain.setBounds (r.removeFromRight (transferAgain.idealWidth (r.getHeight())));
}

void HostMismatchNotice::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (theme::popup);
    g.fillRoundedRectangle (bounds, theme::corner);
    g.setColour (theme::warn.withAlpha (0.7f));
    g.drawRoundedRectangle (bounds.reduced (0.5f), theme::corner, 1.0f);
    g.fillRoundedRectangle (bounds.withWidth (4.0f), 2.0f);
    auto r = getLocalBounds().withTrimmedLeft (14);
    r.setRight (transferAgain.getX() - 10);
    g.setColour (theme::text);
    g.setFont (theme::font (12.0f));
    g.drawFittedText (text, r, juce::Justification::centredLeft, 2, 0.9f);
}

// ---- EmptyState ------------------------------------------------------------------------------------

EmptyState::EmptyState (AppContext& c) : ctx (c)
{
    action.setFilled (true);
    if (ctx.standalone)
    {
        action.setIcon (Icon::Import);
        action.setPrimary (true);
        action.setText ("Import Audio");
        action.onClick = [this] { ctx.commands.perform (Command::ImportAudio); };
    }
    else
    {
        action.setIcon (Icon::Record);
        action.setOnColour (theme::record);
        action.onClick = [this] { ctx.commands.perform (Command::ToggleTransfer); };
    }
    addAndMakeVisible (action);
    ctx.session.addListener (this);
    changed();
    if (! ctx.standalone) startTimerHz (4); // follows the host's channel layout (see isMonoInstance)
}

EmptyState::~EmptyState() { ctx.session.removeListener (this); }

bool EmptyState::shouldShow() const { return ctx.session.document().tracks.empty(); }

bool EmptyState::readMonoInstance()
{
    const bool mono = isMonoInstance != nullptr && isMonoInstance();
    if (mono == monoInstance) return false;
    monoInstance = mono;
    return true;
}

void EmptyState::timerCallback()
{
    if (readMonoInstance()) changed(); // the owner lays the card out again (onVisibilityMayHaveChanged)
}

int EmptyState::fitTo (int availableHeight)
{
    readMonoInstance();
    const bool transfer = ! ctx.standalone && ctx.engine.jobs().empty(); // the steps of a transfer
    const int full = ctx.standalone ? 228 : 296;
    // The mono note matters more than the card's last paragraph (R3-04): in a short editor that goes first.
    const bool note = transfer && monoInstance && full - compactSaving + monoNoteHeight <= availableHeight;
    const bool shortCard = transfer && full + (note ? monoNoteHeight : 0) > availableHeight;
    if (note != noteShown || shortCard != compact)
    {
        noteShown = note;
        compact = shortCard;
        resized();
        repaint();
    }
    return (compact ? full - compactSaving : full) + (noteShown ? monoNoteHeight : 0);
}

void EmptyState::setFileDragActive (bool active)
{
    if (dragActive == active) return;
    dragActive = active;
    repaint();
}

void EmptyState::changed()
{
    if (! ctx.standalone)
    {
        const bool armed = ctx.engine.isTransferArmed();
        action.setText (ctx.engine.isRecording() ? "Recording" : (armed ? "Armed: press play in the host" : "Arm Transfer"));
        action.setToggleState (armed, juce::dontSendNotification);
        resized();
    }
    action.setVisible (ctx.engine.jobs().empty());
    repaint();
    if (onVisibilityMayHaveChanged) onVisibilityMayHaveChanged();
}

void EmptyState::resized()
{
    const int w = juce::jmin (getWidth() - 48, action.idealWidth (30) + 14);
    const int bottom = getHeight() - (noteShown ? monoNoteHeight : 0);
    action.setBounds (getLocalBounds().withSizeKeepingCentre (juce::jmax (40, w), 30).withY (bottom - 30 - 26));
}

void EmptyState::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (theme::panel); // opaque: the note canvas behind shows its own hint for an empty project
    g.fillRoundedRectangle (bounds, 10.0f);
    g.setColour (dragActive ? theme::accent : theme::outline.brighter (0.1f));
    g.drawRoundedRectangle (bounds.reduced (0.5f), 10.0f, dragActive ? 1.5f : 1.0f);

    auto r = getLocalBounds().reduced (28, 24);
    const auto jobs = ctx.engine.jobs();
    if (noteShown)
    {
        // below the steps and the button: a separator line and the note
        auto note = r.removeFromBottom (monoNoteHeight - 14);
        r.removeFromBottom (14);
        g.setColour (theme::outline);
        g.fillRect (note.getX(), note.getY() - 1, note.getWidth(), 1);
        note.removeFromTop (10);
        g.setColour (theme::accent);
        g.fillRoundedRectangle (note.removeFromLeft (3).withTrimmedBottom (4).toFloat(), 1.5f);
        note.removeFromLeft (10);
        g.setColour (theme::textDim);
        g.setFont (theme::font (12.0f));
        g.drawFittedText ("Mono instance: edits one channel. In dual mono on a stereo track, left and right are separate "
                          "instances, each with its own transfer.",
                          note, juce::Justification::topLeft, 3, 1.0f);
    }
    drawIcon (g, jobs.empty() ? (ctx.standalone ? Icon::Drop : Icon::Record) : Icon::Note, r.removeFromTop (34).toFloat().withSizeKeepingCentre (30.0f, 30.0f),
              jobs.empty() && ! ctx.standalone ? theme::record : theme::accent);
    r.removeFromTop (12);

    juce::String title, body;
    if (! jobs.empty())
    {
        const auto& job = jobs.front();
        title = (job.stage == JobInfo::Stage::Analysing ? "Finding the notes in " : "Loading ") + job.name;
        body = "The notes appear here as soon as the analysis has finished.";
    }
    else if (ctx.standalone)
    {
        title = "Start with a recording";
        body = "Drop an audio file anywhere in this window, or import one. VibeMelo finds the notes, and every note can then be tuned, moved, stretched and shaped.";
    }
    else
    {
        title = "Transfer audio from your host";
        body = "1.  Arm the transfer.\n2.  Play the passage you want to edit in your host.\n3.  Stop the host: the passage appears here as notes, and the transfer disarms.";
        if (! compact) body << "\n\nFrom then on VibeMelo plays the edited audio in place of the track. You can also drop an audio file here.";
    }
    g.setColour (theme::text);
    g.setFont (theme::font (16.0f, true));
    g.drawFittedText (title, r.removeFromTop (24), juce::Justification::centred, 1);
    r.removeFromTop (8);
    g.setColour (theme::textDim);
    g.setFont (theme::font (13.0f));
    const bool list = ! ctx.standalone && jobs.empty();
    g.drawFittedText (body, r.withTrimmedBottom (jobs.empty() ? 44 : 20).reduced (list ? 24 : 0, 0), list ? juce::Justification::topLeft : juce::Justification::centredTop, 9, 1.0f);

    if (! jobs.empty())
    {
        const auto bar = juce::Rectangle<float> (bounds.getX() + 40.0f, bounds.getBottom() - 36.0f, bounds.getWidth() - 80.0f, 4.0f);
        g.setColour (theme::control);
        g.fillRoundedRectangle (bar, 2.0f);
        g.setColour (theme::accent);
        g.fillRoundedRectangle (bar.withWidth (juce::jmax (4.0f, bar.getWidth() * jobs.front().progress)), 2.0f);
    }
}
} // namespace vm::ui
