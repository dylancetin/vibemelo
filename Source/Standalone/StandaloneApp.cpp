// The standalone application: one window around the VibeMelo editor, titled with the project, with the audio
// device handled by JUCE's StandalonePluginHolder. Replaces JUCE's default standalone wrapper
// (JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP), which adds an options button and an "audio input is muted" banner
// that make no sense for an editor that plays its own project.
//
// Files: a command line argument or a file-open event of the operating system opens a project (.vibemelo) or
// imports an audio file.
// Test hooks (scripts/linux/shot.sh): VIBEMELO_OPEN=<file> opens that file at startup; VIBEMELO_WINDOW_SIZE=WxH
// puts the window at 0,0 with exactly that size. Options --ui-scale=<factor> (global UI scale, to check high-DPI
// rendering), --host-ui (lay the editor out as it appears inside a plugin host, with the transfer button) and
// --host-mono (with --host-ui: as a one-channel instance).
#include "Plugin/PluginProcessor.h"
#include "UI/PluginEditor.h"
#include "UI/Shell/ShellActions.h"
#include "UI/Theme.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <iostream>

#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>

namespace
{
class MainWindow : public juce::DocumentWindow
{
public:
    MainWindow (juce::StandalonePluginHolder& h, juce::PropertySet& s)
        : DocumentWindow ("VibeMelo", vm::ui::theme::window, DocumentWindow::allButtons, false), holder (h), settings (s)
    {
        setUsingNativeTitleBar (true);
        editor = dynamic_cast<VibeMeloEditor*> (holder.processor->createEditorIfNeeded());
        jassert (editor != nullptr);
        setContentNonOwned (editor, true);
        setResizable (true, false);
        if (auto* c = editor->getConstrainer())
            setResizeLimits (c->getMinimumWidth(), c->getMinimumHeight(), c->getMaximumWidth(), c->getMaximumHeight());

        const auto fixedSize = juce::SystemStats::getEnvironmentVariable ("VIBEMELO_WINDOW_SIZE", {});
        const int fixedWidth = fixedSize.upToFirstOccurrenceOf ("x", false, true).getIntValue();
        const int fixedHeight = fixedSize.fromFirstOccurrenceOf ("x", false, true).getIntValue();
        if (fixedWidth > 0 && fixedHeight > 0)
        {
            // test hook: exact size in screen pixels at the top-left corner
            const auto scale = double (juce::Desktop::getInstance().getGlobalScaleFactor());
            setResizeLimits (64, 64, 32000, 32000);
            addToDesktop();
            setBounds (0, 0, juce::roundToInt (fixedWidth / scale), juce::roundToInt (fixedHeight / scale));
            restoreBounds = false;
        }
        else
        {
            addToDesktop();
            const auto saved = settings.getValue ("windowState");
            if (saved.isEmpty() || ! restoreWindowStateFromString (saved))
            {
                const auto area = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea;
                centreWithSize (juce::jmin (1440, area.getWidth() - 40), juce::jmin (900, area.getHeight() - 40));
            }
        }
        setVisible (true);
        editor->grabKeyboardFocus();
    }

    ~MainWindow() override
    {
        if (restoreBounds) settings.setValue ("windowState", getWindowStateAsString());
        clearContentComponent();
        if (editor != nullptr)
        {
            holder.processor->editorBeingDeleted (editor);
            delete editor;
        }
    }

    VibeMeloEditor* getEditor() const { return editor; }

    void closeButtonPressed() override
    {
        if (auto* app = juce::JUCEApplicationBase::getInstance()) app->systemRequestedQuit();
    }

    /** Keys arrive here when no component inside the editor has the focus. */
    bool keyPressed (const juce::KeyPress& key) override { return editor != nullptr && editor->handleShortcut (key); }

    void activeWindowStatusChanged() override
    {
        DocumentWindow::activeWindowStatusChanged();
        if (isActiveWindow() && editor != nullptr && juce::Component::getCurrentlyFocusedComponent() == nullptr) editor->grabKeyboardFocus();
    }

private:
    juce::StandalonePluginHolder& holder;
    juce::PropertySet& settings;
    VibeMeloEditor* editor = nullptr;
    bool restoreBounds = true;
};

class VibeMeloApp : public juce::JUCEApplication, private vm::SessionListener
{
public:
    VibeMeloApp() = default;

    const juce::String getApplicationName() override { return JucePlugin_Name; }
    const juce::String getApplicationVersion() override { return JucePlugin_VersionString; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const juce::String&) override
    {
        for (const auto& argument : getCommandLineParameterArray())
        {
            if (argument.startsWith ("--ui-scale="))
            {
                const auto scale = argument.fromFirstOccurrenceOf ("=", false, false).getFloatValue();
                if (scale >= 0.5f && scale <= 4.0f) juce::Desktop::getInstance().setGlobalScaleFactor (scale);
            }
            else if (argument == "--host-ui" || argument.startsWith ("--host-ui="))
            {
                // --host-ui previews the editor as in a host; --host-ui=logic also as in Logic (its keys)
                const auto host = argument.fromFirstOccurrenceOf ("=", false, false);
                vm::ui::standaloneBridge().previewHostUi = true;
                vm::ui::standaloneBridge().previewLogicKeys = host.equalsIgnoreCase ("logic");
                if (host.isNotEmpty() && ! host.equalsIgnoreCase ("logic"))
                    std::cerr << "--host-ui: unknown host \"" << host << "\", known: logic\n";
            }
            else if (argument == "--host-mono")
            {
                vm::ui::standaloneBridge().previewMonoInstance = true; // with --host-ui: as a one-channel instance
            }
        }

        juce::PropertiesFile::Options options;
        options.applicationName = getApplicationName();
        options.filenameSuffix = ".settings";
        options.osxLibrarySubFolder = "Application Support";
        options.folderName = juce::String (
           #if JUCE_LINUX || JUCE_BSD
            "~/.config"
           #else
            ""
           #endif
        );
        properties.setStorageParameters (options);
        auto* settings = properties.getUserSettings();

        // The editor plays its own project: no audio input is opened (and no microphone permission is needed).
        juce::Array<juce::StandalonePluginHolder::PluginInOuts> channels;
        channels.add (juce::StandalonePluginHolder::PluginInOuts { 0, 2 });
        holder = std::make_unique<juce::StandalonePluginHolder> (settings, false, juce::String(), nullptr, channels, false);
        holder->getMuteInputValue().setValue (false);

        vm::ui::standaloneBridge().showAudioSettings = [this] { showAudioSettings(); };

        window = std::make_unique<MainWindow> (*holder, *settings);
        if (auto* editor = window->getEditor())
        {
            session = &editor->context().session;
            session->addListener (this);
        }
        updateTitle();

        const auto fromEnvironment = juce::SystemStats::getEnvironmentVariable ("VIBEMELO_OPEN", {});
        if (fromEnvironment.isNotEmpty()) openFile (juce::File::getCurrentWorkingDirectory().getChildFile (fromEnvironment));
        openFromArguments (getCommandLineParameterArray());
    }

    void shutdown() override
    {
        vm::ui::standaloneBridge().showAudioSettings = nullptr;
        if (session != nullptr) session->removeListener (this);
        session = nullptr;
        window.reset(); // deletes the editor before the processor goes
        if (holder != nullptr) holder->stopPlaying();
        holder.reset();
        properties.saveIfNeeded();
        properties.closeFiles();
    }

    void systemRequestedQuit() override
    {
        if (quitPending) return;
        auto* editor = window != nullptr ? window->getEditor() : nullptr;
        if (editor == nullptr)
        {
            quit();
            return;
        }
        // dialogs opened by the editor (file choosers, alerts) would block the prompt: close them first
        if (juce::ModalComponentManager::getInstance()->cancelAllModalComponents())
        {
            juce::Timer::callAfterDelay (100, [] {
                if (auto* app = juce::JUCEApplicationBase::getInstance()) app->systemRequestedQuit();
            });
            return;
        }
        quitPending = true;
        editor->confirmClose ([this] (bool proceed)
        {
            quitPending = false;
            if (proceed) quit();
        });
    }

    /** macOS sends file-open events (double-clicked documents, files dropped on the dock icon) here. */
    void anotherInstanceStarted (const juce::String& commandLine) override
    {
        openFromArguments (juce::StringArray::fromTokens (commandLine, true));
    }

private:
    void openFromArguments (const juce::StringArray& arguments)
    {
        for (const auto& argument : arguments)
        {
            const auto text = argument.unquoted();
            if (text.isEmpty() || text.startsWithChar ('-')) continue;
            const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (text);
            if (file.existsAsFile()) openFile (file);
        }
    }

    void openFile (const juce::File& file)
    {
        if (window == nullptr || window->getEditor() == nullptr) return;
        if (! file.existsAsFile())
        {
            juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                              .withIconType (juce::MessageBoxIconType::WarningIcon)
                                              .withTitle ("File not found")
                                              .withMessage (file.getFullPathName() + " does not exist.")
                                              .withButton ("OK")
                                              .withAssociatedComponent (window.get()),
                                          nullptr);
            return;
        }
        window->getEditor()->openFile (file);
    }

    void showAudioSettings()
    {
        auto selector = std::make_unique<juce::AudioDeviceSelectorComponent> (holder->deviceManager, 0, 0, 1, 2, false, false, true, false);
        selector->setSize (480, 360);
        juce::DialogWindow::LaunchOptions options;
        options.content.setOwned (selector.release());
        options.dialogTitle = "Audio Settings";
        options.dialogBackgroundColour = vm::ui::theme::popup;
        options.componentToCentreAround = window.get();
        options.escapeKeyTriggersCloseButton = true;
        options.useNativeTitleBar = true;
        options.resizable = false;
        options.launchAsync();
    }

    void updateTitle()
    {
        if (window == nullptr || session == nullptr) return;
        auto& engine = dynamic_cast<VibeMeloProcessor&> (*holder->processor).engine();
        const auto file = engine.projectFile();
        const auto name = file == juce::File() ? juce::String ("Untitled") : file.getFileNameWithoutExtension();
        const auto title = name + (engine.isDirty() ? "*" : "") + " - " + getApplicationName();
        if (window->getName() != title) window->setName (title);
    }

    void documentChanged (const vm::DocumentChange&) override { updateTitle(); }
    void undoStateChanged() override { updateTitle(); }
    void projectFileChanged() override { updateTitle(); }

    juce::ApplicationProperties properties;
    std::unique_ptr<juce::StandalonePluginHolder> holder;
    std::unique_ptr<MainWindow> window;
    vm::Session* session = nullptr;
    bool quitPending = false;
};
} // namespace

START_JUCE_APPLICATION (VibeMeloApp)
