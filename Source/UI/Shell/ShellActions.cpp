#include "UI/NoteEditor/EditorCommon.h"
#include "ShellActions.h"
#include "Core/Analysis/Analysis.h"
#include "Engine/AudioFileIO.h"
#include "UI/Panels/Dialogs.h"
#include "UI/Shell/CommandInfo.h"
#include "UI/Shell/VmLookAndFeel.h"

namespace vm::ui
{
namespace
{
/** Copied notes are shared by all editors of the process and survive closing an editor. */
edit::Clipboard& clipboard()
{
    static edit::Clipboard c;
    return c;
}

juce::File& lastDirectory()
{
    static juce::File dir = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    return dir;
}

const char* const projectWildcard = "*.vibemelo";

/** The keyboard shortcut list of the Help menu, generated from the command table. */
class ShortcutList : public juce::Component
{
public:
    ShortcutList()
    {
        juce::String group;
        for (const auto& info : allCommands())
        {
            if (info.keys.empty()) continue;
            if (info.group != group)
            {
                group = info.group;
                rows.push_back ({ group, {}, true });
            }
            // a key the host takes (Logic's screenset keys) is listed greyed out; an alternative key replaces it
            const auto shown = displayedKey (info.id);
            const bool taken = ! shown.isValid();
            rows.push_back ({ nameFor (info), describeKey (taken ? info.keys.front() : shown), false, taken });
            anyTaken = anyTaken || taken;
        }
        if (anyTaken)
            note = "Greyed-out keys are taken by the host's own key commands before VibeMelo gets them. "
                   "Use the toolbar, the menus or the right-click menu instead.";
        // two columns, split at a group heading near the middle
        std::size_t split = rows.size();
        for (std::size_t i = rows.size() / 2; i < rows.size(); ++i)
            if (rows[i].heading)
            {
                split = i;
                break;
            }
        firstColumn = split;
        const auto height = [this] (std::size_t from, std::size_t to)
        {
            int h = 0;
            for (std::size_t i = from; i < to; ++i) h += rows[i].heading ? headingHeight : rowHeight;
            return h;
        };
        setSize (2 * columnWidth + 3 * margin, juce::jmax (height (0, split), height (split, rows.size())) + 2 * margin + noteHeight());
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::popup);
        if (note.isNotEmpty())
        {
            g.setColour (theme::textDim);
            g.setFont (theme::font (12.5f));
            g.drawFittedText (note, margin, margin, getWidth() - 2 * margin, noteHeight(), juce::Justification::centredLeft, 2);
        }
        int x = margin, y = margin + noteHeight();
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            if (i == firstColumn)
            {
                x += columnWidth + margin;
                y = margin + noteHeight();
            }
            const auto& row = rows[i];
            if (row.heading)
            {
                g.setColour (theme::accent);
                g.setFont (theme::font (11.0f, true));
                g.drawText (row.name.toUpperCase(), x, y + 10, columnWidth, headingHeight - 12, juce::Justification::centredLeft, false);
                g.setColour (theme::outline.brighter (0.1f));
                g.fillRect (x, y + headingHeight - 2, columnWidth, 1);
                y += headingHeight;
            }
            else
            {
                g.setColour (theme::text);
                g.setFont (theme::font (12.5f));
                g.drawText (row.name, x, y, columnWidth - 110, rowHeight, juce::Justification::centredLeft, true);
                g.setColour (row.takenByHost ? theme::textDim.withMultipliedAlpha (0.4f) : theme::textDim);
                g.drawText (row.keys, x + columnWidth - 110, y, 110, rowHeight, juce::Justification::centredRight, false);
                y += rowHeight;
            }
        }
    }

private:
    struct Row
    {
        juce::String name, keys;
        bool heading = false;
        bool takenByHost = false;
    };
    int noteHeight() const { return note.isEmpty() ? 0 : 44; }
    static juce::String nameFor (const CommandInfo& info)
    {
        auto name = info.name.upToLastOccurrenceOf ("...", false, false);
        if (info.id >= Command::ResetPitchCenter && info.id <= Command::ResetAll) name = "Reset " + name;
        return name;
    }
    static constexpr int rowHeight = 21, headingHeight = 34, columnWidth = 300, margin = 22;
    std::vector<Row> rows;
    std::size_t firstColumn = 0;
    bool anyTaken = false;
    juce::String note;
};
} // namespace

StandaloneBridge& standaloneBridge()
{
    static StandaloneBridge bridge;
    return bridge;
}

edit::Grid gridFromSnap (const SnapSettings& snap)
{
    edit::Grid grid;
    grid.division = snap.gridBeats > 0.0 ? juce::jlimit (1, 64, juce::roundToInt (4.0 / snap.gridBeats)) : 16;
    grid.feel = snap.gridTriplets ? edit::GridFeel::Triplet : edit::GridFeel::Straight;
    return grid;
}

edit::PitchSnap editPitchSnap (PitchSnap s)
{
    switch (s)
    {
        case PitchSnap::Off: return edit::PitchSnap::Off;
        case PitchSnap::Semitone: return edit::PitchSnap::Semitone;
        case PitchSnap::Scale: return edit::PitchSnap::Scale;
    }
    return edit::PitchSnap::Semitone;
}

ShellActions::ShellActions (AppContext& c, juce::Component& o) : ctx (c), owner (o)
{
    ctx.session.addListener (this);
    wasExporting = ctx.engine.isExporting();
    reportedImportErrors = ctx.engine.importErrorCount();
}

ShellActions::~ShellActions()
{
    ctx.session.removeListener (this);
    *alive = false;
}

bool ShellActions::isProjectFile (const juce::File& f) { return f.hasFileExtension ("vibemelo"); }

bool ShellActions::isImportableFile (const juce::File& f)
{
    return f.existsAsFile() && ! isProjectFile (f) && juce::WildcardFileFilter (importFileWildcard(), {}, {}).isFileSuitable (f);
}

bool ShellActions::hasSelection() const
{
    const auto* track = ctx.activeTrack();
    if (track == nullptr) return false;
    for (const auto id : ctx.session.selection())
        if (track->findNote (id) != nullptr) return true;
    return false;
}

std::vector<const Track*> ShellActions::tracksWithNotes() const
{
    std::vector<const Track*> tracks;
    for (const auto& t : ctx.session.document().tracks)
        if (! t.notes.empty()) tracks.push_back (&t);
    return tracks;
}

// ---- editing helpers -------------------------------------------------------------------------------

bool ShellActions::editDocument (const juce::String& name, const std::function<edit::EditResult (Document&)>& op)
{
    edit::EditResult result;
    const bool changed = ctx.session.perform (name, [&] (Document& d)
    {
        result = op (d);
        return RenderRanges();
    });
    if (! changed && result.failure != nullptr) status (juce::String (result.failure));
    return changed;
}

bool ShellActions::editSelection (const juce::String& name, const std::function<edit::EditResult (Document&, Track&, const edit::NoteIds&)>& op)
{
    const auto trackId = ctx.session.activeTrackId();
    const auto ids = ctx.selectedNotes();
    if (trackId == 0 || ids.empty()) return false;
    return editDocument (name, [&] (Document& d)
    {
        auto* track = d.findTrack (trackId);
        return track != nullptr ? op (d, *track, ids) : edit::EditResult();
    });
}

void ShellActions::resetSelection (const juce::String& what, unsigned flags)
{
    editSelection ("Reset " + what, [flags] (Document&, Track& t, const edit::NoteIds& ids) { return edit::resetEdits (t, ids, flags); });
}

void ShellActions::removeTrack (TrackId id)
{
    if (ctx.engine.isTrackBusy (id))
        for (const auto& job : ctx.engine.jobs())
            if (job.track == id) ctx.engine.cancelJob (job.id);
    editDocument ("Remove Track", [id] (Document& d) { return edit::removeTrack (d, id); });
}

void ShellActions::copySelection()
{
    if (const auto* track = ctx.activeTrack())
    {
        clipboard() = edit::copyNotes (*track, ctx.selectedNotes());
        status (juce::String (int (clipboard().notes.size())) + (clipboard().notes.size() == 1 ? " note copied" : " notes copied"));
    }
}

void ShellActions::paste()
{
    const auto trackId = ctx.session.activeTrackId();
    double time = ctx.engine.position();
    const auto& snap = ctx.session.snap();
    if (snap.timeSnap) time = edit::snapTimeToGrid (ctx.session.document().tempo, time, gridFromSnap (snap));

    edit::NoteIds created;
    const bool ok = editDocument ("Paste", [&] (Document& d)
    {
        auto r = edit::pasteNotes (d, trackId, clipboard(), time);
        // result.created also lists the right parts of notes cut by the paste; select only what lies in the pasted range
        if (const auto* t = d.findTrack (trackId))
            for (const auto id : r.created)
                if (const auto* n = t->findNote (id))
                    if (n->start >= time - 1.0e-6 && n->end <= time + clipboard().duration() + 1.0e-6) created.push_back (id);
        return r;
    });
    if (ok && ! created.empty()) ctx.session.setSelection (std::set<NoteId> (created.begin(), created.end()));
}

// ---- detection -------------------------------------------------------------------------------------

void ShellActions::detectKey()
{
    const auto tracks = tracksWithNotes();
    if (tracks.empty()) return;
    const auto estimate = vm::detectKey (tracks);
    const auto name = juce::String (edit::keyName (estimate.scale));
    const auto confidence = juce::String (juce::roundToInt (estimate.confidence * 100.0f)) + " % confidence";
    if (editDocument ("Detect Key", [&] (Document& d) { return edit::setScale (d, estimate.scale); }))
        status ("Key detected: " + name + " (" + confidence + ")");
    else
        status ("The key already is " + name + " (" + confidence + ")");
}

void ShellActions::detectChords()
{
    const auto tracks = tracksWithNotes();
    if (tracks.empty()) return;
    auto chords = vm::detectChords (tracks, ctx.session.document().tempo);
    const int count = int (chords.size());
    if (count == 0)
    {
        status ("No chords found in the notes");
        return;
    }
    if (editDocument ("Detect Chords", [&] (Document& d) { return edit::replaceChords (d, std::move (chords)); }))
        status (juce::String (count) + (count == 1 ? " chord detected" : " chords detected"));
    else
        status ("The chord track already matches the notes");
    if (! ctx.view.showChordLane)
    {
        ctx.view.showChordLane = true;
        ctx.view.changed();
    }
}

void ShellActions::detectTempo()
{
    const auto* track = ctx.activeTrack();
    if (track == nullptr || track->audio == nullptr || detectingTempo) return;
    detectingTempo = true;
    status ("Detecting tempo...");
    // The estimate reads the whole audio: run it off the message thread on the (immutable, shared) audio.
    juce::Thread::launch ([this, audio = track->audio, weak = std::weak_ptr<bool> (alive)]
    {
        const auto estimate = vm::detectTempo (*audio);
        juce::MessageManager::callAsync ([this, estimate, weak]
        {
            const auto stillAlive = weak.lock();
            if (stillAlive == nullptr || ! *stillAlive) return;
            detectingTempo = false;
            if (estimate.confidence <= 0.0f || estimate.bpm <= 0.0)
            {
                status ("No steady tempo found in this track");
                return;
            }
            const auto text = juce::String (estimate.bpm, 1) + " bpm (" + juce::String (juce::roundToInt (estimate.confidence * 100.0f)) + " % confidence)";
            if (editDocument ("Detect Tempo", [&] (Document& d) { return edit::setConstantTempo (d, estimate.bpm, edit::NoteTiming::KeepSeconds); }))
                status ("Tempo detected: " + text);
            else
                status ("The tempo already is " + text);
        });
    });
}

// ---- file ------------------------------------------------------------------------------------------

void ShellActions::showError (const juce::String& title, const juce::String& message)
{
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::WarningIcon)
                                      .withTitle (title)
                                      .withMessage (message)
                                      .withButton ("OK")
                                      .withAssociatedComponent (&owner),
                                  nullptr);
}

void ShellActions::showAbout()
{
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::InfoIcon)
                                      .withTitle ("VibeMelo")
                                      .withMessage (juce::String ("Version ") + JucePlugin_VersionString
                                                    + "\n\nNote-based pitch and time editing for recorded audio."
                                                      "\nEvery note of a recording can be moved, tuned, stretched and shaped.")
                                      .withButton ("Close")
                                      .withAssociatedComponent (&owner),
                                  nullptr);
}

void ShellActions::showShortcuts()
{
    juce::DialogWindow::LaunchOptions options;
    auto list = std::make_unique<ShortcutList>();
    auto viewport = std::make_unique<juce::Viewport>();
    const int height = juce::jmin (list->getHeight(), juce::jmax (360, owner.getHeight() - 120));
    viewport->setSize (list->getWidth() + (height < list->getHeight() ? 10 : 0), height);
    viewport->setScrollBarsShown (true, false);
    viewport->setViewedComponent (list.release(), true);
    options.content.setOwned (viewport.release());
    options.dialogTitle = "Keyboard Shortcuts";
    options.dialogBackgroundColour = theme::popup;
    options.componentToCentreAround = &owner;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
}

void ShellActions::confirmDiscard (std::function<void (bool)> proceed)
{
    if (! ctx.standalone || ! ctx.engine.isDirty())
    {
        proceed (true);
        return;
    }
    const auto file = ctx.engine.projectFile();
    const auto name = file == juce::File() ? juce::String ("this project") : "\"" + file.getFileNameWithoutExtension() + "\"";
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                      .withTitle ("Save changes?")
                                      .withMessage ("You have unsaved changes in " + name + ". They are lost if you do not save them.")
                                      .withButton ("Save")
                                      .withButton ("Don't Save")
                                      .withButton ("Cancel")
                                      .withAssociatedComponent (&owner),
                                  [this, proceed, weak = std::weak_ptr<bool> (alive)] (int result)
                                  {
                                      if (weak.expired()) return;
                                      if (result == 1) saveProject (proceed);
                                      else proceed (result == 2);
                                  });
}

void ShellActions::newProject()
{
    confirmDiscard ([this] (bool ok)
    {
        if (! ok) return;
        closeAllDialogs();
        ctx.engine.newProject();
        status ("New project");
    });
}

void ShellActions::loadProject (const juce::File& file)
{
    closeAllDialogs();
    const auto result = ctx.engine.loadProject (file);
    if (result.failed()) showError ("Could not open project", "\"" + file.getFileName() + "\" could not be opened.\n\n" + result.getErrorMessage());
    else
    {
        lastDirectory() = file.getParentDirectory();
        status ("Opened " + file.getFileName());
    }
}

void ShellActions::openProject()
{
    confirmDiscard ([this] (bool ok)
    {
        if (! ok) return;
        chooser = std::make_unique<juce::FileChooser> ("Open Project", lastDirectory(), projectWildcard, true, false, &owner);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  const auto file = fc.getResult();
                                  if (file != juce::File()) loadProject (file);
                              });
    });
}

void ShellActions::openFile (const juce::File& file)
{
    if (isProjectFile (file))
    {
        if (! ctx.standalone)
        {
            showError ("Could not open project", "Project files can be opened in the VibeMelo application. Inside a host, the host's session stores the project.");
            return;
        }
        confirmDiscard ([this, file] (bool ok)
        {
            if (ok) loadProject (file);
        });
    }
    else
        importFiles ({ file });
}

void ShellActions::writeProject (const juce::File& file, const std::function<void (bool)>& done)
{
    const auto result = ctx.engine.saveProject (file);
    if (result.failed()) showError ("Could not save project", "\"" + file.getFileName() + "\" could not be saved.\n\n" + result.getErrorMessage());
    else
    {
        lastDirectory() = file.getParentDirectory();
        status ("Saved " + file.getFileName());
    }
    if (done) done (result.wasOk());
}

void ShellActions::saveProject (std::function<void (bool)> done)
{
    const auto file = ctx.engine.projectFile();
    if (file == juce::File()) saveProjectAs (std::move (done));
    else writeProject (file, done);
}

void ShellActions::saveProjectAs (std::function<void (bool)> done)
{
    auto suggestion = ctx.engine.projectFile();
    if (suggestion == juce::File())
    {
        juce::String name = "Untitled";
        if (const auto* track = ctx.activeTrack())
            if (! track->name.empty()) name = juce::File::createLegalFileName (juce::String (track->name));
        suggestion = lastDirectory().getChildFile (name + ".vibemelo");
    }
    chooser = std::make_unique<juce::FileChooser> ("Save Project", suggestion, projectWildcard, true, false, &owner);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this, done] (const juce::FileChooser& fc)
                          {
                              auto file = fc.getResult();
                              if (file == juce::File())
                              {
                                  if (done) done (false);
                                  return;
                              }
                              writeProject (file.withFileExtension ("vibemelo"), done);
                          });
}

void ShellActions::importAudio()
{
    chooser = std::make_unique<juce::FileChooser> ("Import Audio", lastDirectory(), importFileWildcard(), true, false, &owner);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectMultipleItems,
                          [this] (const juce::FileChooser& fc) { importFiles (fc.getResults()); });
}

void ShellActions::importFiles (const juce::Array<juce::File>& files)
{
    juce::StringArray rejected;
    for (const auto& file : files)
    {
        if (isImportableFile (file))
        {
            lastDirectory() = file.getParentDirectory();
            pendingImports.insert (ctx.engine.importFile (file));
        }
        else
            rejected.add (file.getFileName());
    }
    if (! rejected.isEmpty())
        showError ("Could not import audio", rejected.joinIntoString (", ")
                                                 + (rejected.size() == 1 ? " is not an audio file VibeMelo can read." : " are not audio files VibeMelo can read.")
                                                 + "\n\nSupported formats: WAV, AIFF, FLAC, Ogg Vorbis and MP3.");
}

void ShellActions::analysisProgressChanged()
{
    if (pendingImports.empty()) return;
    std::set<std::uint64_t> running;
    for (const auto& job : ctx.engine.jobs()) running.insert (job.id);

    bool finished = false;
    for (auto it = pendingImports.begin(); it != pendingImports.end();)
    {
        // an import job turns into the analysis of its new track; it is over once the id is gone
        if (running.count (*it) == 0)
        {
            it = pendingImports.erase (it);
            finished = true;
        }
        else
            ++it;
    }
    if (finished)
    {
        // only a failure that happened since the last look: the engine keeps the text of an old one
        const int failures = ctx.engine.importErrorCount();
        if (failures != reportedImportErrors) showError ("Could not import audio", ctx.engine.lastImportError());
        reportedImportErrors = failures;
    }
}

void ShellActions::exportProgressChanged()
{
    const bool exporting = ctx.engine.isExporting();
    if (wasExporting && ! exporting)
    {
        const auto result = ctx.engine.lastExportResult();
        // the export dialog reports the outcome itself; say it here only when it has been closed meanwhile
        if (isExportDialogOpen (ctx)) {}
        else if (result.failed()) showError ("Could not export audio", result.getErrorMessage());
        else status ("Export finished");
    }
    wasExporting = exporting;
}

// ---- command table ---------------------------------------------------------------------------------

void ShellActions::registerCommands()
{
    using C = Command;
    auto& cmd = ctx.commands;
    auto& session = ctx.session;
    auto& engine = ctx.engine;

    const auto selection = [this] { return hasSelection(); };
    const auto tracks = [this] { return hasTracks(); };
    const auto activeTrack = [this] { return ctx.activeTrack() != nullptr; };
    const auto activeNotes = [this]
    {
        const auto* t = ctx.activeTrack();
        return t != nullptr && ! t->notes.empty();
    };
    const auto anyNotes = [this] { return ! tracksWithNotes().empty(); };

    // ---- file
    if (ctx.standalone)
    {
        cmd.set (C::NewProject, [this] { newProject(); });
        cmd.set (C::OpenProject, [this] { openProject(); });
        cmd.set (C::SaveProject, [this] { saveProject(); }, [this] { return ctx.engine.isDirty() || ctx.engine.projectFile() == juce::File(); });
        cmd.set (C::SaveProjectAs, [this] { saveProjectAs(); });
        cmd.set (C::AudioSettings, [] { standaloneBridge().showAudioSettings(); }, [] { return standaloneBridge().showAudioSettings != nullptr; });
    }
    cmd.set (C::ImportAudio, [this] { importAudio(); });
    cmd.set (C::ExportAudio, [this] { showExportDialog (ctx, nullptr); }, [this, tracks] { return tracks() && ! ctx.engine.isExporting(); });

    // ---- edit
    // A master level change the top bar has not committed yet (the wheel is still settling) becomes its undo step
    // first: Undo then reverts it, and the late commit cannot overwrite what was undone.
    cmd.set (C::Undo, [this, &session] { ctx.engine.commitPendingMasterGainDb(); session.undo(); }, [&session] { return session.canUndo(); });
    cmd.set (C::Redo, [this, &session] { ctx.engine.commitPendingMasterGainDb(); session.redo(); }, [&session] { return session.canRedo(); });
    cmd.set (C::Cut, [this]
    {
        copySelection();
        editSelection ("Cut", [] (Document&, Track& t, const edit::NoteIds& ids) { return edit::deleteNotes (t, ids); });
    }, selection);
    cmd.set (C::Copy, [this] { copySelection(); }, selection);
    cmd.set (C::Paste, [this] { paste(); },
             [this] { return ! clipboard().empty() && edit::canPaste (ctx.session.document(), ctx.session.activeTrackId(), clipboard()); });
    cmd.set (C::Delete, [this] { editSelection ("Delete Notes", [] (Document&, Track& t, const edit::NoteIds& ids) { return edit::deleteNotes (t, ids); }); },
             selection);
    cmd.set (C::SelectAll, [&session] { session.selectAll (session.activeTrackId()); }, activeNotes);
    cmd.set (C::DeselectAll, [&session] { session.clearSelection(); }, [&session] { return ! session.selection().empty(); });

    const auto select = [this] (const edit::NoteIds& ids) { ctx.session.setSelection (std::set<NoteId> (ids.begin(), ids.end())); };
    cmd.set (C::InvertSelection, [this, select]
    {
        if (const auto* t = ctx.activeTrack()) select (edit::invertSelection (*t, ctx.selectedNotes()));
    }, activeNotes);
    cmd.set (C::SelectSamePitch, [this, select]
    {
        if (const auto* t = ctx.activeTrack()) select (edit::notesWithSamePitch (*t, ctx.selectedNotes()));
    }, selection);
    cmd.set (C::SelectSamePitchClass, [this, select]
    {
        if (const auto* t = ctx.activeTrack()) select (edit::notesWithSamePitchClass (*t, ctx.selectedNotes()));
    }, selection);
    cmd.set (C::SelectEdited, [this, select]
    {
        if (const auto* t = ctx.activeTrack())
        {
            const auto ids = edit::editedNotes (*t);
            select (ids);
            status (ids.empty() ? juce::String ("No note of this track has been edited")
                                : juce::String (int (ids.size())) + (ids.size() == 1 ? " edited note selected" : " edited notes selected"));
        }
    }, activeNotes);

    // ---- notes
    cmd.set (C::SplitAtPlayhead, [this]
    {
        const auto trackId = ctx.session.activeTrackId();
        const double time = ctx.engine.position();
        const auto* track = ctx.activeTrack();
        if (track == nullptr) return;
        // the selected notes under the playhead, or failing that whichever note sounds there
        edit::NoteIds targets;
        for (const auto id : ctx.selectedNotes())
            if (const auto* n = track->findNote (id))
                if (n->start < time && time < n->end) targets.push_back (id);
        if (targets.empty())
            if (const auto id = edit::noteAtTime (*track, time)) targets.push_back (id);
        if (targets.empty())
        {
            status ("There is no note at the playhead to split");
            return;
        }
        editDocument ("Split Note", [&] (Document& d)
        {
            edit::EditResult all;
            const char* failure = nullptr;
            for (const auto id : targets)
            {
                const auto r = edit::splitNote (d, trackId, id, time);
                if (r.changed) all.merge (r);
                else if (r.failure != nullptr) failure = r.failure;
            }
            if (! all.changed) all.failure = failure;
            return all;
        });
    }, activeNotes);
    cmd.set (C::MergeNotes, [this]
    {
        if (! editSelection ("Merge Notes", [] (Document&, Track& t, const edit::NoteIds& ids) { return edit::mergeNotes (t, ids); }))
            status ("These notes cannot be merged: select neighbouring notes that are still in their original order");
    }, [this] { return ctx.selectedNotes().size() >= 2 && hasSelection(); });
    cmd.set (C::ToggleMute, [this] { editSelection ("Mute Notes", [] (Document&, Track& t, const edit::NoteIds& ids) { return edit::toggleMuted (t, ids); }); },
             selection);

    const auto nudge = [this] (int steps)
    {
        const auto snap = noteeditor::pitchSnapMode (ctx);
        editSelection (steps > 0 ? "Pitch Up" : "Pitch Down",
                       [=] (Document& d, Track& t, const edit::NoteIds& ids) { return edit::nudgePitch (d, t, ids, steps, snap); });
    };
    const auto octave = [this] (double semitones)
    {
        editSelection (semitones > 0 ? "Octave Up" : "Octave Down",
                       [=] (Document& d, Track& t, const edit::NoteIds& ids) { return edit::movePitch (d, t, ids, semitones); });
    };
    cmd.set (C::NudgePitchUp, [nudge] { nudge (1); }, selection);
    cmd.set (C::NudgePitchDown, [nudge] { nudge (-1); }, selection);
    cmd.set (C::NudgeOctaveUp, [octave] { octave (12.0); }, selection);
    cmd.set (C::NudgeOctaveDown, [octave] { octave (-12.0); }, selection);

    namespace R = edit::Reset;
    const auto reset = [&] (C c, const char* what, unsigned flags) { cmd.set (c, [this, what, flags] { resetSelection (what, flags); }, selection); };
    reset (C::ResetPitchCenter, "Pitch Centre", R::PitchCenter);
    reset (C::ResetPitchModulation, "Pitch Modulation", R::PitchModulation);
    reset (C::ResetPitchDrift, "Pitch Drift", R::PitchDrift);
    reset (C::ResetFormants, "Formants", R::Formants);
    reset (C::ResetAmplitude, "Level", R::Gain | R::Mute);
    reset (C::ResetFades, "Fades", R::Fades);
    reset (C::ResetTiming, "Timing", R::Timing);
    reset (C::ResetTimeHandles, "Time Handles", R::TimeHandles);
    reset (C::ResetAttackSpeed, "Attack Speed", R::AttackSpeed);
    reset (C::ResetAll, "All Edits", R::All);

    // ---- macros, detection, context editors
    cmd.set (C::CorrectPitchMacro, [this] { showCorrectPitchDialog (ctx, nullptr); }, activeNotes);
    cmd.set (C::QuantizeTimeMacro, [this] { showQuantizeTimeDialog (ctx, nullptr); }, activeNotes);
    cmd.set (C::LevelingMacro, [this] { showLevelingDialog (ctx, nullptr); }, activeNotes);
    cmd.set (C::SibilantBalance, [this] { showSibilantBalanceDialog (ctx, nullptr); }, activeNotes);
    cmd.set (C::DetectKey, [this] { detectKey(); }, anyNotes);
    cmd.set (C::DetectChords, [this] { detectChords(); }, anyNotes);
    cmd.set (C::DetectTempo, [this] { detectTempo(); }, [this]
    {
        const auto* t = ctx.activeTrack();
        return t != nullptr && t->audio != nullptr && ! detectingTempo && ! ctx.engine.isHosted(); // a host dictates the tempo
    });
    cmd.set (C::EditScale, [this] { showScaleEditor (ctx, nullptr); });
    cmd.set (C::EditTempo, [this] { showTempoDialog (ctx, nullptr); });

    // ---- transport
    // enabled only while it would do something: in a plugin whose host is not processing (or is playing), Space
    // and the other transport keys then go to the host (see editorOwnsKey)
    cmd.set (C::PlayStop, [&engine] { engine.togglePlay(); },
             [this] { return ctx.engine.isPlaying() || (hasTracks() && ctx.engine.canPlayLocally()); },
             [&engine] { return engine.isPlaying(); });
    cmd.set (C::Stop, [&engine] { engine.stop(); }, [&engine] { return engine.isPlaying(); });
    cmd.set (C::GoToStart, [&engine] { engine.locate (0.0); });
    cmd.set (C::GoToEnd, [&engine] { engine.locate (engine.document().endTime()); }, tracks);
    const auto cycleSelection = [this]
    {
        double start = 0.0, end = 0.0;
        const auto* t = ctx.activeTrack();
        if (t == nullptr || ! edit::selectionBounds (*t, ctx.selectedNotes(), start, end)) return false;
        ctx.engine.setCycleRange (start, end);
        return true;
    };
    cmd.set (C::ToggleCycle, [this, cycleSelection]
    {
        const bool on = ! ctx.engine.isCycleEnabled();
        if (on && ctx.engine.cycleRange().isEmpty() && ! cycleSelection()) ctx.engine.setCycleRange (0.0, ctx.engine.document().endTime());
        ctx.engine.setCycleEnabled (on);
    }, tracks, [&engine] { return engine.isCycleEnabled(); });
    cmd.set (C::CycleFromSelection, [this, cycleSelection]
    {
        if (cycleSelection()) ctx.engine.setCycleEnabled (true);
    }, selection);
    if (! ctx.standalone)
        cmd.set (C::ToggleTransfer, [&engine] { engine.setTransferArmed (! engine.isTransferArmed()); }, {}, [&engine] { return engine.isTransferArmed(); });

    // ---- view (the two panel toggles are registered by the editor, the zoom commands by the note editor)
    const auto viewToggle = [&] (C c, bool EditorViewState::* field)
    {
        cmd.set (c, [this, field]
        {
            ctx.view.*field = ! (ctx.view.*field);
            ctx.view.changed();
        }, {}, [this, field] { return ctx.view.*field; });
    };
    viewToggle (C::ToggleChordLane, &EditorViewState::showChordLane);
    viewToggle (C::ToggleTempoLane, &EditorViewState::showTempoLane);
    viewToggle (C::TogglePitchCurves, &EditorViewState::showPitchCurves);
    viewToggle (C::ToggleReferenceTracks, &EditorViewState::showReferenceTracks);
    viewToggle (C::ToggleFollowPlayhead, &EditorViewState::followPlayhead);

    // ---- tracks
    cmd.set (C::AddTrack, [this] { importAudio(); });
    cmd.set (C::RemoveTrack, [this] { removeTrack (ctx.session.activeTrackId()); }, activeTrack);
    const auto reanalyse = [&] (C c, Algorithm algorithm)
    {
        cmd.set (c, [this, algorithm]
        {
            const auto* t = ctx.activeTrack();
            if (t == nullptr || t->algorithm == algorithm) return;
            ctx.engine.reanalyse (t->id, algorithm);
        }, [this]
        {
            const auto* t = ctx.activeTrack();
            return t != nullptr && t->audio != nullptr && ! ctx.engine.isTrackBusy (t->id);
        }, [this, algorithm]
        {
            const auto* t = ctx.activeTrack();
            return t != nullptr && t->algorithm == algorithm;
        });
    };
    reanalyse (C::ReanalyseMelodic, Algorithm::Melodic);
    reanalyse (C::ReanalysePercussive, Algorithm::Percussive);
    reanalyse (C::ReanalyseUniversal, Algorithm::Universal);

    // ---- tools
    for (const auto tool : allTools())
        cmd.set (commandForTool (tool), [this, tool] { ctx.view.setTool (tool); }, {}, [this, tool] { return ctx.view.tool == tool; });
}
} // namespace vm::ui
