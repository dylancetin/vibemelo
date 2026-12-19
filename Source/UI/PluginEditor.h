// The root editor: creates the AppContext and the look-and-feel and lays out the application shell (menu bar,
// top bar, toolbar, track list, note editor, inspector, status bar). Used as the plugin editor in a host and as
// the content of the standalone application's window.
#pragma once
#include "Plugin/PluginProcessor.h"
#include "UI/AppContext.h"
#include <juce_audio_processors/juce_audio_processors.h>

class VibeMeloEditor : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget
{
public:
    explicit VibeMeloEditor (VibeMeloProcessor&);
    ~VibeMeloEditor() override;

    vm::ui::AppContext& context();

    // ---- used by the standalone application ----
    /** Opens a project file (after the unsaved-changes prompt) or imports an audio file. */
    void openFile (const juce::File&);
    /** Asks about unsaved changes; proceed is true once the project may be closed. Asynchronous. */
    void confirmClose (std::function<void (bool proceed)>);
    /** Performs the command bound to a key press. True if the key belongs to the editor (see editorOwnsKey), even
        when its command is disabled, so that it does not reach the host; false for other keys and behind a dialog. */
    bool handleShortcut (const juce::KeyPress&);

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void parentHierarchyChanged() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override;
    void fileDragExit (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    struct Shell;
    std::unique_ptr<Shell> shell;
    struct KeyFocusGuard;
    std::unique_ptr<KeyFocusGuard> keyFocus; // keeps the host's key presses coming to the editor; the key log
    std::unique_ptr<juce::Component> grip; // resize corner, in a host
    /** In a host: sets the resize limits for the display the editor is on now. */
    void fitLimitsToDisplay();
    bool fileDragActive = false;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VibeMeloEditor)
};
