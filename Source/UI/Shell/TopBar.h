// Top bar: wordmark, transport, position, tempo / signature, key, master level with peak meter, activity
// indicator, undo / redo, import / export (standalone) or the transfer button (in a host), panel toggles.
#pragma once
#include "UI/Shell/ShellActions.h"
#include "UI/Shell/ShellLayout.h"
#include "UI/Shell/Widgets.h"

namespace vm::ui
{
/** A recessed read-out with a small caption that can be clicked (position, tempo, key). */
class Readout : public juce::Button
{
public:
    Readout (const juce::String& caption, bool monospaced);
    void setCaption (const juce::String& c);
    void setValue (const juce::String& v);
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    juce::String caption, value;
    bool mono;
};

/** Master level slider next to a stereo peak meter fed from Engine::outputLevels. */
class MasterSection : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit MasterSection (AppContext&);
    ~MasterSection() override;
    /** Called from the top bar's timer. */
    void tick();
    void paint (juce::Graphics&) override;
    void resized() override;
    /** From the top bar: when the document's level changes (undo, redo, another project) a deferred commit is dropped. */
    void documentChanged (const DocumentChange&);

private:
    /** JUCE wraps every wheel notch in drag start / end notifications; this tells them apart from a mouse drag. */
    struct LevelSlider : juce::Slider
    {
        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            const juce::ScopedValueSetter<bool> scope (inWheel, true);
            juce::Slider::mouseWheelMove (e, w);
        }
        bool inWheel = false;
    };

    void commit();

    AppContext& ctx;
    LevelSlider slider;
    bool dragging = false, commitPending = false;
    juce::uint32 lastChangeMs = 0;
    juce::Rectangle<int> iconArea, meterArea;
    float shown[2] { 0.0f, 0.0f };
    float held[2] { 0.0f, 0.0f };
    int clipHold = 0;
};

/** Spinning arc while the engine analyses, renders or exports. */
class ActivityIndicator : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit ActivityIndicator (AppContext&);
    void tick();
    void paint (juce::Graphics&) override;

private:
    AppContext& ctx;
    bool busy = false;
    float phase = 0.0f;
};

/** The plugin's transfer button: idle, armed (waiting for the host to play) and recording. */
class TransferButton : public juce::Button
{
public:
    explicit TransferButton (AppContext&);
    void tick();
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    AppContext& ctx;
    int state = 0; // 0 idle, 1 armed, 2 recording
    float blink = 0.0f;
};

class TopBar : public juce::Component, private SessionListener, private juce::Timer, private juce::ChangeListener
{
public:
    TopBar (AppContext&, ShellActions&, ShellLayout&);
    ~TopBar() override;

    /** Updates enabled / toggle states and texts; cheap, called on every relevant change. */
    void refresh();
    std::function<void()> onLayoutChanged; // the position mode is part of the saved layout

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override { returnFocusToEditor (*this); }

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override { refresh(); }
    void documentChanged (const DocumentChange& change) override
    {
        master.documentChanged (change);
        refresh();
    }
    void selectionChanged() override { refresh(); }
    void activeTrackChanged() override { refresh(); }
    void undoStateChanged() override { refresh(); }
    void transportChanged() override { refresh(); }
    void analysisProgressChanged() override { refresh(); }
    void exportProgressChanged() override { refresh(); }
    void updatePosition();

    AppContext& ctx;
    ShellLayout& layout;

    juce::Rectangle<int> wordmarkArea;
    IconButton toStart { Icon::ToStart }, play { Icon::Play }, cycle { Icon::Cycle };
    Readout position { "BAR", true }, tempo { "TEMPO", false }, key { "KEY", false };
    MasterSection master;
    ActivityIndicator activity;
    IconButton undo { Icon::Undo }, redo { Icon::Redo };
    IconButton importButton { Icon::Import }, exportButton { Icon::Export };
    std::unique_ptr<TransferButton> transfer;
    IconButton trackListToggle { Icon::PanelLeft }, inspectorToggle { Icon::PanelRight };
    std::vector<int> separators;
    double shownPosition = -1.0e9;
};
} // namespace vm::ui
