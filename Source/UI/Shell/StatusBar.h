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
class EmptyState : public juce::Component, private SessionListener
{
public:
    explicit EmptyState (AppContext&);
    ~EmptyState() override;

    /** True while there is nothing to edit (no tracks). The editor shows the card then. */
    bool shouldShow() const;
    /** Plugin: true if this instance processes one channel. The card then explains that in a host's dual-mono
        mode (one instance per channel of a stereo track, as Logic offers it) each channel is transferred and
        edited on its own. Without it the card has no such note. */
    std::function<bool()> isMonoInstance;
    /** The card's height for the current content. */
    int preferredHeight() const;
    std::function<void()> onVisibilityMayHaveChanged;
    void setFileDragActive (bool active);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void documentChanged (const DocumentChange&) override { changed(); }
    void analysisProgressChanged() override { changed(); }
    void transportChanged() override { changed(); }
    void changed();
    bool showsMonoNote() const;

    static constexpr int monoNoteHeight = 70;
    AppContext& ctx;
    IconButton action;
    bool dragActive = false;
};
} // namespace vm::ui
