// The note editor: time ruler, key / chord lanes, tempo lane, pitch ruler, note canvas, scrollbars.
//
// For the host (the shell):
//   * Construct it with the AppContext and give it bounds; it lays out everything inside and keeps all parts
//     aligned to ctx.view. It listens to the session and to ctx.view itself.
//   * It registers the handlers of ZoomInTime, ZoomOutTime, ZoomInPitch, ZoomOutPitch, ZoomToFit and
//     ZoomToSelection on ctx.commands.
//   * It keeps ctx.view in the session's uiState (child "NoteEditor") and restores it when constructed and when a
//     project is loaded, so construct it before anything that wants to read the restored ctx.view.
//   * Keyboard: the canvas takes the focus on click and handles only the arrow keys, Tab and Escape (Escape only
//     when there is a drag to cancel or a selection to drop); everything else goes on to its parents.
//   * Audio files dropped on it are imported (FileDragAndDropTarget).
#pragma once
#include "UI/AppContext.h"
#include "UI/Panels/TempoLane.h"

namespace vm::ui
{
namespace noteeditor
{
    class NoteCanvas;
    class TimeRuler;
    class PitchRuler;
    class SnapButton;
    class LaneHeader;
    class KeyLane;
    class ChordLane;
}

class NoteEditorPanel : public juce::Component,
                        public juce::FileDragAndDropTarget,
                        private SessionListener,
                        private juce::ChangeListener,
                        private juce::ScrollBar::Listener,
                        private juce::ValueTree::Listener,
                        private juce::Timer
{
public:
    explicit NoteEditorPanel (AppContext&);
    ~NoteEditorPanel() override;

    /** Gives the keyboard focus to the note canvas (e.g. after a dialog closes). */
    void focusCanvas();
    /** The note canvas, the component that normally has the keyboard focus. */
    juce::Component& canvasComponent();
    /** Shows all notes of the active track (the ZoomToFit command). */
    void zoomToFit();
    /** Area of the note canvas inside the panel. */
    juce::Rectangle<int> canvasBounds() const;

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override;
    void fileDragExit (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    // SessionListener
    void documentChanged (const DocumentChange&) override;
    void selectionChanged() override;
    void activeTrackChanged() override;
    void editSettingsChanged() override;
    void transportChanged() override;
    void analysisProgressChanged() override;
    void renderProgressChanged() override;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void scrollBarMoved (juce::ScrollBar*, double newRangeStart) override;
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeRedirected (juce::ValueTree&) override;
    void timerCallback() override;

    void registerCommands();
    void updateScrollBars();
    void repaintAxes();
    void restoreView();
    void storeView();
    /** Chooses a view for the active track: its notes' pitch range and the first stretch of time. */
    void fitActiveTrack (bool wholeTrack);
    void fitRange (double start, double end, double lowPitch, double highPitch, bool fitTime);
    void zoomTime (double factor);
    void zoomPitch (double factor);
    bool activeTrackHasNotes() const;

    AppContext& ctx;
    std::unique_ptr<noteeditor::NoteCanvas> canvas;
    std::unique_ptr<noteeditor::TimeRuler> timeRuler;
    std::unique_ptr<noteeditor::PitchRuler> pitchRuler;
    std::unique_ptr<noteeditor::SnapButton> snapButton;
    std::unique_ptr<noteeditor::LaneHeader> keyHeader, chordHeader, tempoHeader;
    std::unique_ptr<noteeditor::KeyLane> keyLane;
    std::unique_ptr<noteeditor::ChordLane> chordLane;
    TempoLane tempoLane;
    juce::ScrollBar horizontalBar { false }, verticalBar { true };

    bool updatingBars = false, storingView = false, restoringView = false;
    bool shownChordLane = true, shownTempoLane = false;
    bool pendingFit = false;       // a fit is wanted but the canvas has no size yet
    bool hadNotes = false;         // the active track had notes at the last look
    double lastPosition = -1.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoteEditorPanel)
};
} // namespace vm::ui
