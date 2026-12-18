// The command handlers of the shell: file, edit, notes, detection, transport, view, track and tool commands,
// plus the asynchronous file dialogs and prompts they need. One instance per editor.
#pragma once
#include "UI/AppContext.h"

namespace vm::ui
{
/** What the standalone application offers to the editor (set by the app; empty inside a plugin host). */
struct StandaloneBridge
{
    std::function<void()> showAudioSettings;
    /** Screenshot aid (standalone option --host-ui): build the editor the way it looks inside a plugin host. */
    bool previewHostUi = false;
    /** With --host-ui=logic: behave as inside Logic (shortcuts that Logic takes are not shown). */
    bool previewLogicKeys = false;
    /** With --host-ui and --host-mono: show the editor as a one-channel instance (a mono or dual-mono insert). */
    bool previewMonoInstance = false;
};
StandaloneBridge& standaloneBridge();

/** Grid used by commands that snap to the session's time grid (a 1/16 grid when the grid follows the zoom). */
edit::Grid gridFromSnap (const SnapSettings&);
edit::PitchSnap editPitchSnap (PitchSnap);

class ShellActions : private SessionListener
{
public:
    ShellActions (AppContext&, juce::Component& owner);
    ~ShellActions() override;

    /** Registers every handler on ctx.commands. */
    void registerCommands();

    /** One-line feedback for the status bar ("Key detected: D Minor"). */
    std::function<void (const juce::String&)> onStatus;

    // ---- file ----
    void newProject();
    void openProject();
    /** done (true) once the project is on disk; done (false) if the user cancelled or saving failed. */
    void saveProject (std::function<void (bool)> done = {});
    void saveProjectAs (std::function<void (bool)> done = {});
    void importAudio();
    void importFiles (const juce::Array<juce::File>&);
    /** Opens a project file (after the unsaved-changes prompt) or imports an audio file. */
    void openFile (const juce::File&);
    /** Asks what to do with unsaved changes; proceed is true if they were saved or may be discarded. */
    void confirmDiscard (std::function<void (bool proceed)>);
    void showError (const juce::String& title, const juce::String& message);
    void showAbout();
    void showShortcuts();

    static bool isProjectFile (const juce::File&);
    static bool isImportableFile (const juce::File&);

    // ---- helpers shared with the bars ----
    /** Runs an edit on the active track with the selected notes as one undo step. */
    bool editSelection (const juce::String& name, const std::function<edit::EditResult (Document&, Track&, const edit::NoteIds&)>&);
    /** Runs a document edit as one undo step; the failure text of an impossible request goes to the status bar. */
    bool editDocument (const juce::String& name, const std::function<edit::EditResult (Document&)>&);
    void removeTrack (TrackId);
    void status (const juce::String& text)
    {
        if (onStatus) onStatus (text);
    }

private:
    void analysisProgressChanged() override;
    void exportProgressChanged() override;

    void loadProject (const juce::File&);
    void writeProject (const juce::File&, const std::function<void (bool)>& done);
    void copySelection();
    void paste();
    void detectKey();
    void detectChords();
    void detectTempo();
    void resetSelection (const juce::String& what, unsigned flags);
    bool hasSelection() const;
    bool hasTracks() const { return ! ctx.session.document().tracks.empty(); }
    std::vector<const Track*> tracksWithNotes() const;

    AppContext& ctx;
    juce::Component& owner;
    std::unique_ptr<juce::FileChooser> chooser;
    std::set<std::uint64_t> pendingImports;
    int reportedImportErrors = 0;
    bool wasExporting = false;
    bool detectingTempo = false;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
    JUCE_DECLARE_NON_COPYABLE (ShellActions)
};
} // namespace vm::ui
