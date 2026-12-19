// Slim status bar: a hint for the current tool or the latest feedback message on the left; background
// activity, selection and audio format on the right.
#pragma once
#include "UI/Shell/Widgets.h"

namespace vm::ui
{
class StatusBar : public juce::Component, private SessionListener, private juce::Timer, private juce::ChangeListener
{
public:
    static constexpr int height = 24;

    explicit StatusBar (AppContext&);
    ~StatusBar() override;

    /** Shows a message in place of the tool hint for a while (ticks of the 4 Hz timer; 20 is about 5 seconds). */
    void showMessage (const juce::String&, int ticks = 20);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { returnFocusToEditor (*this); }

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override { update(); }
    void documentChanged (const DocumentChange&) override { update(); }
    void selectionChanged() override { update(); }
    void activeTrackChanged() override { update(); }
    void analysisProgressChanged() override { update(); }
    void renderProgressChanged() override { update(); }
    void exportProgressChanged() override { update(); }
    void transportChanged() override { update(); }
    void update();

    AppContext& ctx;
    juce::String message, hint, activity, selection, format;
    bool activityBusy = false;
    int messageTicks = 0;
    std::uint32_t seenPlayRefusals = 0;
    std::uint64_t seenTransfers = 0;
    std::uint32_t seenArmedBounces = 0;
};

/** Plugin: a notice over the top of the note editor when the host's audio no longer matches the transfer (the region
    was moved or changed in the host, see Engine::hostMismatch). VibeMelo passes the host's audio through there;
    the notice says so and offers to transfer again or to play the edits anyway. */
class HostMismatchNotice : public juce::Component, private juce::Timer
{
public:
    static constexpr int height = 34;

    explicit HostMismatchNotice (AppContext&);
    /** Called when the notice shows or hides; the owner lays it out. */
    std::function<void()> onVisibilityChanged;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void dismiss(); // the user saw it: not shown again for the same place
    void hide();

    AppContext& ctx;
    IconButton transferAgain, playAnyway, close;
    juce::String text;
};

/** Card shown over the empty note editor: how to get audio in, or the progress of the first import. */
class EmptyState : public juce::Component, private SessionListener, private juce::Timer
{
public:
    explicit EmptyState (AppContext&);
    ~EmptyState() override;

    /** True while there is nothing to edit (no tracks). The editor shows the card then. */
    bool shouldShow() const;
    /** Plugin: true if this instance processes one channel (a mono insert, or one of the instances of a host's
        dual-mono insert on a stereo track). The card then has a note that this instance edits one channel. Polled
        (the host may change the layout while the editor is open). */
    std::function<bool()> isMonoInstance;
    /** Lays out the card's content for the height the editor has for it and returns the card's height (at most
        availableHeight unless even the shortest card is taller). In a short editor the card leaves out its last
        paragraph, first to make room for the mono note; the note is shown only if it then fits whole. */
    int fitTo (int availableHeight);
    std::function<void()> onVisibilityMayHaveChanged;
    void setFileDragActive (bool active);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void documentChanged (const DocumentChange&) override { changed(); }
    void analysisProgressChanged() override { changed(); }
    void transportChanged() override { changed(); }
    void timerCallback() override;
    void changed();
    bool readMonoInstance(); // true if it changed

    static constexpr int monoNoteHeight = 58, compactSaving = 68;
    AppContext& ctx;
    IconButton action;
    bool dragActive = false;
    bool monoInstance = false; // isMonoInstance(), as last read
    bool noteShown = false, compact = false; // as fitTo() laid out the card
};
} // namespace vm::ui
