#include "UI/NoteEditor/NoteEditorPanel.h"
#include "UI/NoteEditor/EditorCommon.h"
#include "UI/NoteEditor/HarmonyLanes.h"
#include "UI/NoteEditor/NoteCanvas.h"
#include "UI/NoteEditor/Rulers.h"

namespace vm::ui
{
using namespace noteeditor;

namespace
{
    constexpr int kScrollBarSize = 13;
    constexpr double kLowestPitch = 11.5, kHighestPitch = 132.5;

    bool isAudioFile (const juce::String& path)
    {
        return juce::File (path).hasFileExtension ("wav;aif;aiff;flac;ogg;mp3");
    }
}

NoteEditorPanel::NoteEditorPanel (AppContext& c) : ctx (c), tempoLane (c)
{
    setOpaque (true);
    restoreView();

    canvas = std::make_unique<NoteCanvas> (ctx);
    timeRuler = std::make_unique<TimeRuler> (ctx);
    pitchRuler = std::make_unique<PitchRuler> (ctx);
    snapButton = std::make_unique<SnapButton> (ctx);
    keyHeader = std::make_unique<LaneHeader> ("KEY");
    chordHeader = std::make_unique<LaneHeader> ("CHORDS");
    tempoHeader = std::make_unique<LaneHeader> ("TEMPO");
    keyLane = std::make_unique<KeyLane> (ctx);
    chordLane = std::make_unique<ChordLane> (ctx);

    const auto size = [this] { return canvas->getLocalBounds(); };
    timeRuler->canvasSize = size;
    pitchRuler->canvasSize = size;
    keyLane->canvasSize = size;
    chordLane->canvasSize = size;

    for (auto* child : std::initializer_list<juce::Component*> { canvas.get(), timeRuler.get(), pitchRuler.get(), snapButton.get(), keyHeader.get(),
                                                                 chordHeader.get(), tempoHeader.get(), keyLane.get(), chordLane.get(), &tempoLane,
                                                                 &horizontalBar, &verticalBar })
        addAndMakeVisible (child);

    for (auto* bar : { &horizontalBar, &verticalBar })
    {
        bar->setAutoHide (false);
        bar->setColour (juce::ScrollBar::thumbColourId, theme::controlActive);
        bar->setColour (juce::ScrollBar::trackColourId, theme::panel);
        bar->setColour (juce::ScrollBar::backgroundColourId, theme::panel);
        bar->addListener (this);
    }

    shownChordLane = ctx.view.showChordLane;
    shownTempoLane = ctx.view.showTempoLane;
    hadNotes = activeTrackHasNotes();
    // a view stored for this very track is kept; anything else gets a fresh fit once there is a size
    pendingFit = hadNotes && juce::int64 (editorState (ctx).getProperty (ids::viewTrack, juce::int64 (0))) != juce::int64 (ctx.session.activeTrackId());

    registerCommands();
    ctx.session.addListener (this);
    ctx.view.addChangeListener (this);
    ctx.session.uiState().addListener (this);
    startTimerHz (60);
}

NoteEditorPanel::~NoteEditorPanel()
{
    stopTimer();
    ctx.session.uiState().removeListener (this);
    ctx.view.removeChangeListener (this);
    ctx.session.removeListener (this);
    for (const auto command : { Command::ZoomInTime, Command::ZoomOutTime, Command::ZoomInPitch, Command::ZoomOutPitch, Command::ZoomToFit, Command::ZoomToSelection })
        ctx.commands.set (command, {});
}

void NoteEditorPanel::focusCanvas() { canvas->grabKeyboardFocus(); }
juce::Component& NoteEditorPanel::canvasComponent() { return *canvas; }
juce::Rectangle<int> NoteEditorPanel::canvasBounds() const { return canvas->getBounds(); }
bool NoteEditorPanel::activeTrackHasNotes() const { const auto* t = ctx.activeTrack(); return t != nullptr && ! t->notes.empty(); }

// ---- layout ----------------------------------------------------------------------------------------------

void NoteEditorPanel::paint (juce::Graphics& g) { g.fillAll (theme::panel); }

void NoteEditorPanel::resized()
{
    auto area = getLocalBounds();
    const int left = theme::pitchRulerWidth;
    const auto row = [&] (int height, juce::Component& header, juce::Component& lane)
    {
        auto r = area.removeFromTop (height);
        header.setBounds (r.removeFromLeft (left));
        lane.setBounds (r.withTrimmedRight (kScrollBarSize));
    };

    row (theme::rulerHeight, *snapButton, *timeRuler);
    row (theme::laneHeight, *keyHeader, *keyLane);
    chordHeader->setVisible (shownChordLane);
    chordLane->setVisible (shownChordLane);
    if (shownChordLane) row (theme::laneHeight, *chordHeader, *chordLane);
    tempoHeader->setVisible (shownTempoLane);
    tempoLane.setVisible (shownTempoLane);
    if (shownTempoLane) row (TempoLane::preferredHeight(), *tempoHeader, tempoLane);

    auto bottom = area.removeFromBottom (kScrollBarSize);
    bottom.removeFromLeft (left);
    horizontalBar.setBounds (bottom.withTrimmedRight (kScrollBarSize));
    verticalBar.setBounds (area.removeFromRight (kScrollBarSize));
    pitchRuler->setBounds (area.removeFromLeft (left));
    canvas->setBounds (area);

    if (canvas->getWidth() > 0 && canvas->getHeight() > 0)
    {
        if (pendingFit)
        {
            pendingFit = false;
            fitActiveTrack (false);
        }
        else
        {
            constrainView (ctx, canvas->getWidth(), canvas->getHeight());
            ctx.view.changed();
        }
    }
    updateScrollBars();
}

void NoteEditorPanel::updateScrollBars()
{
    if (canvas->getWidth() <= 0 || canvas->getHeight() <= 0) return;
    const juce::ScopedValueSetter<bool> guard (updatingBars, true);
    const auto& v = ctx.view;
    const double visible = canvas->getWidth() / v.pixelsPerSecond, lead = 48.0 / v.pixelsPerSecond;
    horizontalBar.setRangeLimits (std::min (-lead, v.viewStart), std::max (documentEnd (ctx) + visible * 0.75, v.viewStart + visible), juce::dontSendNotification);
    horizontalBar.setCurrentRange (v.viewStart, visible, juce::dontSendNotification);
    horizontalBar.setSingleStepSize (40.0 / v.pixelsPerSecond);

    const double rows = canvas->getHeight() / v.pixelsPerSemitone;
    verticalBar.setRangeLimits (0.0, std::max (rows, kHighestPitch - kLowestPitch), juce::dontSendNotification);
    verticalBar.setCurrentRange (kHighestPitch - v.viewTopPitch, rows, juce::dontSendNotification);
    verticalBar.setSingleStepSize (1.0);
}

void NoteEditorPanel::scrollBarMoved (juce::ScrollBar* bar, double newRangeStart)
{
    if (updatingBars) return;
    if (bar == &horizontalBar) ctx.view.viewStart = newRangeStart;
    else ctx.view.viewTopPitch = kHighestPitch - newRangeStart;
    constrainView (ctx, canvas->getWidth(), canvas->getHeight());
    ctx.view.changed();
}

void NoteEditorPanel::repaintAxes()
{
    timeRuler->repaint();
    pitchRuler->repaint();
    keyLane->repaint();
    chordLane->viewChanged();
    snapButton->repaint();
}

// ---- view state ------------------------------------------------------------------------------------------

void NoteEditorPanel::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (shownChordLane != ctx.view.showChordLane || shownTempoLane != ctx.view.showTempoLane)
    {
        shownChordLane = ctx.view.showChordLane;
        shownTempoLane = ctx.view.showTempoLane;
        resized(); // sends another change once the canvas has its new size
        return;
    }
    canvas->viewChanged();
    repaintAxes();
    tempoLane.repaint();
    updateScrollBars();
    storeView();
}

void NoteEditorPanel::storeView()
{
    if (restoringView) return;
    const juce::ScopedValueSetter<bool> guard (storingView, true);
    auto state = editorState (ctx);
    const auto& v = ctx.view;
    state.setProperty (ids::viewStart, v.viewStart, nullptr);
    state.setProperty (ids::pixelsPerSecond, v.pixelsPerSecond, nullptr);
    state.setProperty (ids::viewTopPitch, v.viewTopPitch, nullptr);
    state.setProperty (ids::pixelsPerSemitone, v.pixelsPerSemitone, nullptr);
    state.setProperty (ids::tool, int (v.tool), nullptr);
    state.setProperty (ids::showPitchCurves, v.showPitchCurves, nullptr);
    state.setProperty (ids::showReferenceTracks, v.showReferenceTracks, nullptr);
    state.setProperty (ids::showChordLane, v.showChordLane, nullptr);
    state.setProperty (ids::showTempoLane, v.showTempoLane, nullptr);
    state.setProperty (ids::followPlayhead, v.followPlayhead, nullptr);
    state.setProperty (ids::auditionOnEdit, v.auditionOnEdit, nullptr);
    state.setProperty (ids::viewTrack, juce::int64 (activeTrackHasNotes() ? ctx.session.activeTrackId() : 0), nullptr);
}

void NoteEditorPanel::restoreView()
{
    const auto state = ctx.session.uiState().getChildWithName ("NoteEditor");
    if (! state.isValid() || ! state.hasProperty (ids::pixelsPerSecond)) return;
    const juce::ScopedValueSetter<bool> guard (restoringView, true);
    auto& v = ctx.view;
    v.viewStart = state.getProperty (ids::viewStart, v.viewStart);
    v.pixelsPerSecond = juce::jlimit (4.0, 4000.0, double (state.getProperty (ids::pixelsPerSecond, v.pixelsPerSecond)));
    v.viewTopPitch = state.getProperty (ids::viewTopPitch, v.viewTopPitch);
    v.pixelsPerSemitone = juce::jlimit (6.0, 120.0, double (state.getProperty (ids::pixelsPerSemitone, v.pixelsPerSemitone)));
    v.tool = Tool (juce::jlimit (0, int (Tool::Zoom), int (state.getProperty (ids::tool, int (v.tool)))));
    v.showPitchCurves = state.getProperty (ids::showPitchCurves, v.showPitchCurves);
    v.showReferenceTracks = state.getProperty (ids::showReferenceTracks, v.showReferenceTracks);
    v.showChordLane = state.getProperty (ids::showChordLane, v.showChordLane);
    v.showTempoLane = state.getProperty (ids::showTempoLane, v.showTempoLane);
    v.followPlayhead = state.getProperty (ids::followPlayhead, v.followPlayhead);
    v.auditionOnEdit = state.getProperty (ids::auditionOnEdit, v.auditionOnEdit);
    v.changed();
}

void NoteEditorPanel::valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier& property)
{
    if (storingView) return;
    if (property == ids::pitchSnapChord || property == ids::pitchLabels)
    {
        canvas->settingsChanged();
        repaintAxes();
    }
}

void NoteEditorPanel::valueTreeRedirected (juce::ValueTree&)
{
    // another project was loaded: take over its view
    restoreView();
    hadNotes = activeTrackHasNotes();
    if (hadNotes && juce::int64 (editorState (ctx).getProperty (ids::viewTrack, juce::int64 (0))) != juce::int64 (ctx.session.activeTrackId())) fitActiveTrack (false);
}

// ---- fitting and zooming ---------------------------------------------------------------------------------

void NoteEditorPanel::fitRange (double start, double end, double lowPitch, double highPitch, bool fitTime)
{
    const double w = canvas->getWidth(), h = canvas->getHeight();
    if (w <= 0.0 || h <= 0.0) { pendingFit = true; return; }
    auto& v = ctx.view;
    if (fitTime)
    {
        v.pixelsPerSecond = juce::jlimit (4.0, 4000.0, (w - 80.0) / std::max (0.05, end - start));
        v.viewStart = start - (w - (end - start) * v.pixelsPerSecond) * 0.5 / v.pixelsPerSecond;
    }
    else v.viewStart = start - 48.0 / v.pixelsPerSecond;

    const double span = std::max (1.0, highPitch - lowPitch) + 5.0; // room above and below
    v.pixelsPerSemitone = juce::jlimit (fitTime ? 6.0 : 12.0, fitTime ? 48.0 : 26.0, h / span);
    v.viewTopPitch = (highPitch + lowPitch) * 0.5 + h / v.pixelsPerSemitone * 0.5;
    constrainView (ctx, w, h);
    v.changed();
}

void NoteEditorPanel::fitActiveTrack (bool wholeTrack)
{
    const auto* track = ctx.activeTrack();
    if (track == nullptr || track->notes.empty()) return;
    auto pitches = displayPitches (*track);
    if (! wholeTrack)
    {
        // the first stretch of time: only the notes that will be in view decide the pitch range
        const double until = track->notes.front().start + std::max (1.0, canvas->getWidth() - 48.0) / ctx.view.pixelsPerSecond;
        std::size_t count = 0;
        while (count < track->notes.size() && track->notes[count].start < until) ++count;
        pitches.resize (std::max<std::size_t> (1, count));
    }
    auto sorted = pitches;
    std::sort (sorted.begin(), sorted.end());
    fitRange (track->notes.front().start, track->notes.back().end, sorted.front(), sorted.back(), wholeTrack);
}

void NoteEditorPanel::zoomToFit() { fitActiveTrack (true); }

void NoteEditorPanel::zoomTime (double factor)
{
    // around the playhead when it is in view, else around the middle
    const double x = ctx.view.xForTime (ctx.engine.position());
    const double anchor = x >= 0.0 && x <= canvas->getWidth() ? x : canvas->getWidth() * 0.5;
    auto& v = ctx.view;
    const double t = v.timeForX (anchor);
    v.pixelsPerSecond = juce::jlimit (4.0, 4000.0, v.pixelsPerSecond * factor);
    v.viewStart = t - anchor / v.pixelsPerSecond;
    constrainView (ctx, canvas->getWidth(), canvas->getHeight());
    v.changed();
}

void NoteEditorPanel::zoomPitch (double factor)
{
    auto& v = ctx.view;
    const double anchor = canvas->getHeight() * 0.5, p = v.pitchForY (anchor);
    v.pixelsPerSemitone = juce::jlimit (6.0, 120.0, v.pixelsPerSemitone * factor);
    v.viewTopPitch = p + anchor / v.pixelsPerSemitone;
    constrainView (ctx, canvas->getWidth(), canvas->getHeight());
    v.changed();
}

void NoteEditorPanel::registerCommands()
{
    auto& commands = ctx.commands;
    const auto hasNotes = [this] { return activeTrackHasNotes(); };
    commands.set (Command::ZoomInTime, [this] { zoomTime (1.5); }, [this] { return ctx.view.pixelsPerSecond < 4000.0; });
    commands.set (Command::ZoomOutTime, [this] { zoomTime (1.0 / 1.5); }, [this] { return ctx.view.pixelsPerSecond > 4.0; });
    commands.set (Command::ZoomInPitch, [this] { zoomPitch (1.25); }, [this] { return ctx.view.pixelsPerSemitone < 120.0; });
    commands.set (Command::ZoomOutPitch, [this] { zoomPitch (1.0 / 1.25); }, [this] { return ctx.view.pixelsPerSemitone > 6.0; });
    commands.set (Command::ZoomToFit, [this] { zoomToFit(); }, hasNotes);
    commands.set (Command::ZoomToSelection, [this]
    {
        const auto* track = ctx.activeTrack();
        if (track == nullptr) return;
        const auto pitches = displayPitches (*track);
        double start = 0.0, end = 0.0, low = 1.0e9, high = -1.0e9;
        if (! edit::selectionBounds (*track, ctx.selectedNotes(), start, end)) return;
        for (std::size_t i = 0; i < track->notes.size(); ++i)
            if (ctx.session.isSelected (track->notes[i].id))
            {
                low = std::min (low, double (pitches[i]));
                high = std::max (high, double (pitches[i]));
            }
        fitRange (start, end, low, high, true);
    }, [this]
    {
        const auto* track = ctx.activeTrack();
        double a = 0.0, b = 0.0;
        return track != nullptr && edit::selectionBounds (*track, ctx.selectedNotes(), a, b);
    });
}

// ---- session ---------------------------------------------------------------------------------------------

void NoteEditorPanel::documentChanged (const DocumentChange& change)
{
    canvas->documentChanged (change);
    if (change.contextChanged || change.kind == DocumentChange::Kind::Reset)
    {
        chordLane->documentChanged();
        repaintAxes();
    }
    const bool notes = activeTrackHasNotes();
    if (notes && ! hadNotes) fitActiveTrack (false); // the first notes of this track have arrived
    hadNotes = notes;
    updateScrollBars();
}

void NoteEditorPanel::selectionChanged() { canvas->selectionChanged(); }

void NoteEditorPanel::activeTrackChanged()
{
    canvas->activeTrackChanged();
    hadNotes = activeTrackHasNotes();
    if (hadNotes) fitActiveTrack (false);
}

void NoteEditorPanel::editSettingsChanged()
{
    canvas->settingsChanged();
    repaintAxes();
}

void NoteEditorPanel::transportChanged()
{
    timeRuler->repaint();
    canvas->repaint(); // the cycle range is tinted on the canvas
}

void NoteEditorPanel::analysisProgressChanged() { canvas->jobsChanged(); }
void NoteEditorPanel::renderProgressChanged() { canvas->renderProgressChanged(); }

void NoteEditorPanel::timerCallback()
{
    const double position = ctx.engine.position();
    if (position == lastPosition) return;
    const bool firstTick = lastPosition < 0.0;
    lastPosition = position;

    // follow: turn the page when the playhead leaves the view. While stopped the playhead only moves when it is
    // located (Go to Start / End, the host's cursor): bring it into view then too, but only when it is really
    // off-screen, so the cursor is never lost. Never while a mouse button is down (a click or scrub in the ruler
    // must not move the view under the mouse), and not on the first tick, which would override the view a reopened
    // editor restores. The stopped case ignores "follow playhead", which is about playback.
    auto& v = ctx.view;
    const bool running = ctx.engine.isRunning();
    const bool follow = ! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown() && (running ? v.followPlayhead : ! firstTick);
    if (follow && ! canvas->isDragging() && canvas->getWidth() > 0)
    {
        const double x = v.xForTime (position), w = canvas->getWidth();
        if (x < 0.0 || x >= (running ? w * 0.94 : w))
        {
            v.viewStart = position - w * 0.08 / v.pixelsPerSecond;
            constrainView (ctx, w, canvas->getHeight());
            v.changed();
        }
    }
    canvas->setPlayhead (position);
    timeRuler->setPlayhead (position);
}

// ---- file drop -------------------------------------------------------------------------------------------

bool NoteEditorPanel::isInterestedInFileDrag (const juce::StringArray& files)
{
    return std::any_of (files.begin(), files.end(), isAudioFile);
}

void NoteEditorPanel::fileDragEnter (const juce::StringArray&, int, int) { canvas->setFileDragHover (true); }
void NoteEditorPanel::fileDragExit (const juce::StringArray&) { canvas->setFileDragHover (false); }

void NoteEditorPanel::filesDropped (const juce::StringArray& files, int, int)
{
    canvas->setFileDragHover (false);
    for (const auto& path : files)
        if (isAudioFile (path)) ctx.engine.importFile (juce::File (path));
}
} // namespace vm::ui
