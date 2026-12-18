// Export dialog: what to export, format, sample rate, bit depth and range; then an asynchronous file chooser,
// Engine::startExport, progress with cancel, and a result message.
#include "Dialogs.h"
#include "DialogPanel.h"
#include "PanelState.h"

namespace vm::ui
{
using namespace panels;

namespace
{
const juce::String dash = juce::String::fromUTF8 ("\xe2\x80\x93");
const juce::String ellipsis = juce::String::fromUTF8 ("\xe2\x80\xa6");

enum Source { Mix = 1, ActiveTrack = 2, EachTrack = 3 };

class ExportPanel final : public DialogPanel, private juce::Timer
{
public:
    explicit ExportPanel (AppContext& c) : DialogPanel (c, "Export Audio"), progressBar (progress)
    {
        const auto& doc = session.document();
        const auto* active = session.activeTrack();
        auto& ui = session.uiState();

        addAndMakeVisible (form);
        form.labelWidth = 96;
        form.padX = 16;
        form.rowGap = 8;

        source.addItem ("Mix of all tracks", Mix);
        source.addItem (active != nullptr ? "Active track: " + juce::String (active->name) : juce::String ("Active track"), ActiveTrack);
        source.addItem ("Each track as its own file", EachTrack);
        source.setItemEnabled (ActiveTrack, active != nullptr && active->audio != nullptr);
        source.setItemEnabled (EachTrack, doc.tracks.size() > 1);
        int wantedSource = int (ui.getProperty ("exportSource", int (Mix)));
        if (wantedSource < Mix || wantedSource > EachTrack || ! source.isItemEnabled (wantedSource)) wantedSource = Mix;
        source.setSelectedId (wantedSource, juce::dontSendNotification);

        const auto cycle = engine.cycleRange();
        range.addItem ("Whole project", 1);
        range.addItem (cycle.isEmpty() ? juce::String ("Cycle range (none set)")
                                       : "Cycle range, " + juce::String (edit::formatSeconds (cycle.start)) + " " + dash + " " + juce::String (edit::formatSeconds (cycle.end)),
                       2);
        range.setItemEnabled (2, ! cycle.isEmpty());
        range.setSelectedId (! cycle.isEmpty() && engine.isCycleEnabled() ? 2 : 1, juce::dontSendNotification);

        format.addItem ("WAV", 1);
        format.addItem ("AIFF", 2);
        format.addItem ("FLAC", 3);
        format.setSelectedId (juce::jlimit (1, 3, int (ui.getProperty ("exportFormat", 1))), juce::dontSendNotification);
        format.onChange = [this] { updateDepths(); };

        ExportOptions probe;
        const double sourceRate = resolveExportSampleRate (doc, probe);
        rate.addItem ("Same as the source, " + sampleRateText (sourceRate), 1);
        int id = 2;
        for (const double r : rates) rate.addItem (sampleRateText (r), id++);
        rate.setSelectedId (juce::jlimit (1, int (rates.size()) + 1, int (ui.getProperty ("exportRate", 1))), juce::dontSendNotification);

        depth.addItem ("16 bit", 16);
        depth.addItem ("24 bit", 24);
        depth.addItem ("32 bit float", 32);
        const int wantedDepth = int (ui.getProperty ("exportDepth", 24));
        depth.setSelectedId (wantedDepth == 16 || wantedDepth == 32 ? wantedDepth : 24, juce::dontSendNotification);
        updateDepths();

        progressBar.setPercentageDisplay (true);
        status.fontSize = 12.5f;
        status.middleEllipsis = true;
        addChildComponent (progressBar);
        addAndMakeVisible (status);

        form.addRow ("Export", { &source });
        form.addRow ("Range", { &range });
        form.addSpace (4);
        form.addRow ("Format", { &format });
        form.addRow ("Sample rate", { &rate });
        form.addRow ("Bit depth", { &depth });

        setButtons ("Export" + ellipsis, "Close");
        const bool anything = doc.endTime() > 0.0;
        okButton.setEnabled (anything);
        setStatus (anything ? juce::String ("Choose where to save in the next step") : juce::String ("There is nothing to export yet"),
                   anything ? theme::textFaint : theme::warn);
        setContentSize (440, form.preferredHeight() + statusHeight);
    }

    juce::String kind() const override { return "export"; }
    bool isBusy() const override { return running; }

private:
    static constexpr int statusHeight = 62;

    void layoutContent (juce::Rectangle<int> area) override
    {
        auto bottom = area.removeFromBottom (statusHeight).reduced (16, 0);
        form.setBounds (area);
        bottom.removeFromTop (4);
        progressBar.setBounds (bottom.removeFromTop (20));
        bottom.removeFromTop (6);
        status.setBounds (bottom.removeFromTop (22));
    }

    void setStatus (const juce::String& s, juce::Colour c, const juce::String& tooltip = {})
    {
        status.setText (s, c);
        status.setTooltip (tooltip);
    }

    void updateDepths()
    {
        const bool wav = format.getSelectedId() == 1;
        depth.setItemEnabled (32, wav);
        if (! wav && depth.getSelectedId() == 32) depth.setSelectedId (24, juce::dontSendNotification);
    }

    AudioFileFormat chosenFormat() const
    {
        return format.getSelectedId() == 2 ? AudioFileFormat::Aiff : format.getSelectedId() == 3 ? AudioFileFormat::Flac : AudioFileFormat::Wav;
    }

    ExportOptions baseOptions() const
    {
        ExportOptions o;
        o.format = chosenFormat();
        const int rateIndex = rate.getSelectedId() - 2;
        o.sampleRate = rateIndex >= 0 && rateIndex < int (rates.size()) ? rates[(std::size_t) rateIndex] : 0.0;
        o.bitDepth = depth.getSelectedId();
        if (range.getSelectedId() == 2)
        {
            const auto cycle = engine.cycleRange();
            o.startTime = cycle.start;
            o.endTime = cycle.end;
        }
        o.masterGainDb = engine.masterGainDb();
        return o;
    }

    static juce::String safeName (const juce::String& name, const juce::String& fallback)
    {
        const auto cleaned = juce::File::createLegalFileName (name).trim();
        return cleaned.isEmpty() ? fallback : cleaned;
    }

    juce::File startDirectory() const
    {
        const juce::File last (session.uiState().getProperty ("exportFolder").toString());
        if (last.isDirectory()) return last;
        const auto project = engine.projectFile();
        if (project.existsAsFile()) return project.getParentDirectory();
        for (const auto type : { juce::File::userMusicDirectory, juce::File::userDocumentsDirectory })
        {
            const auto dir = juce::File::getSpecialLocation (type);
            if (dir.isDirectory()) return dir;
        }
        return juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    }

    void okPressed() override
    {
        if (running)
            return;
        if (done)
        {
            finish (true);
            return;
        }
        auto& ui = session.uiState();
        ui.setProperty ("exportSource", source.getSelectedId(), nullptr);
        ui.setProperty ("exportFormat", format.getSelectedId(), nullptr);
        ui.setProperty ("exportRate", rate.getSelectedId(), nullptr);
        ui.setProperty ("exportDepth", depth.getSelectedId(), nullptr);

        const auto extension = extensionFor (chosenFormat()).trimCharactersAtStart (".");
        const int mode = source.getSelectedId();
        const juce::Component::SafePointer<ExportPanel> safe (this);
        if (mode == EachTrack)
        {
            chooser = std::make_unique<juce::FileChooser> ("Choose a folder for the track files", startDirectory());
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [safe] (const juce::FileChooser& fc)
            {
                if (safe == nullptr || safe->isFinished()) return;
                const auto folder = fc.getResult();
                if (folder != juce::File()) safe->startInFolder (folder);
            });
            return;
        }
        juce::String name = "Mix";
        if (mode == ActiveTrack)
        {
            if (const auto* t = session.activeTrack()) name = safeName (juce::String (t->name), "Track");
        }
        else if (engine.projectFile() != juce::File())
            name = engine.projectFile().getFileNameWithoutExtension();
        // A track is usually named after its source file and the project often sits next to it: a distinct name
        // keeps "Export" + Return from proposing to replace the original recording.
        if (mode == ActiveTrack || name != "Mix") name += "-vibemelo";
        chooser = std::make_unique<juce::FileChooser> ("Export Audio", startDirectory().getChildFile (name + "." + extension), "*." + extension);
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe, mode, extension] (const juce::FileChooser& fc)
                              {
                                  if (safe == nullptr || safe->isFinished()) return;
                                  auto file = fc.getResult();
                                  if (file == juce::File()) return;
                                  if (! file.hasFileExtension (extension)) file = file.withFileExtension (extension);
                                  if (safe->engine.isProjectSourceFile (file))
                                  {
                                      safe->setStatus ("Not exported: " + file.getFileName() + " is source audio of this project. Choose another name.",
                                                       theme::warn, file.getFullPathName());
                                      return;
                                  }
                                  safe->startSingle (file, mode);
                              });
    }

    void startSingle (const juce::File& file, int mode)
    {
        auto o = baseOptions();
        o.file = file;
        o.track = mode == ActiveTrack ? session.activeTrackId() : TrackId (0);
        queue = { o };
        begin (file.getParentDirectory());
    }

    void startInFolder (const juce::File& folder)
    {
        const auto extension = extensionFor (chosenFormat()).trimCharactersAtStart (".");
        queue.clear();
        juce::StringArray used;
        int index = 0;
        for (const auto& t : session.document().tracks)
        {
            ++index;
            if (t.audio == nullptr) continue;
            auto o = baseOptions();
            o.track = t.id;
            // Never replace a file without asking: number the name instead.
            const auto base = safeName (juce::String (t.name), "Track " + juce::String (index));
            auto file = folder.getChildFile (base + "." + extension);
            for (int n = 2; file.exists() || used.contains (file.getFullPathName()); ++n)
                file = folder.getChildFile (base + " (" + juce::String (n) + ")." + extension);
            used.add (file.getFullPathName());
            o.file = file;
            queue.push_back (o);
        }
        if (queue.empty())
        {
            setStatus ("No track has audio to export", theme::warn);
            return;
        }
        begin (folder);
    }

    void begin (const juce::File& folder)
    {
        session.uiState().setProperty ("exportFolder", folder.getFullPathName(), nullptr);
        current = 0;
        total = int (queue.size());
        cancelled = false;
        done = false;
        startNext();
    }

    void startNext()
    {
        if (! engine.startExport (queue[(std::size_t) current]))
        {
            setStatus ("Another export is still running", theme::warn);
            return;
        }
        running = true;
        startTimerHz (20);
        progress = double (current) / double (total);
        progressBar.setVisible (true);
        form.setEnabled (false);
        okButton.setEnabled (false);
        cancelButton.setButtonText ("Cancel");
        const auto& file = queue[(std::size_t) current].file;
        setStatus ((total > 1 ? "Writing " + juce::String (current + 1) + " of " + juce::String (total) + ": " : juce::String ("Writing ")) + file.getFileName(),
                   theme::textDim, file.getFullPathName());
    }

    void exportProgressChanged() override { poll(); }
    // The engine only reports an export that is still running when it next looks, so a very short one ends
    // without any callback: look for ourselves as well.
    void timerCallback() override { poll(); }

    void poll()
    {
        if (! running) return;
        if (engine.isExporting())
        {
            progress = (double (current) + double (engine.exportProgress())) / double (total);
            return;
        }
        const auto result = engine.lastExportResult();
        if (cancelled || result.failed())
        {
            ended (cancelled ? juce::String ("Export cancelled") : "Export failed: " + result.getErrorMessage(), cancelled ? theme::warn : theme::danger, {});
            return;
        }
        if (++current < total)
        {
            startNext();
            return;
        }
        progress = 1.0;
        const auto& last = queue.back();
        const double rateUsed = resolveExportSampleRate (session.document(), last);
        const auto details = sampleRateText (rateUsed) + ", " + (last.bitDepth == 32 && last.format == AudioFileFormat::Wav ? juce::String ("32 bit float") : juce::String (juce::jmin (24, last.bitDepth)) + " bit");
        if (total == 1) ended ("Saved " + last.file.getFileName() + " (" + details + ")", theme::ok, last.file.getFullPathName());
        else ended ("Saved " + juce::String (total) + " files to " + last.file.getParentDirectory().getFileName() + " (" + details + ")", theme::ok,
                    last.file.getParentDirectory().getFullPathName());
        done = true;
        okButton.setButtonText ("Done");
    }

    void ended (const juce::String& message, juce::Colour colour, const juce::String& tooltip)
    {
        running = false;
        stopTimer();
        progressBar.setVisible (false);
        form.setEnabled (true);
        okButton.setEnabled (true);
        okButton.setButtonText ("Export" + ellipsis);
        cancelButton.setButtonText ("Close");
        setStatus (message, colour, tooltip);
    }

    void cancelPressed() override
    {
        if (running)
        {
            cancelled = true;
            engine.cancelExport();
            setStatus ("Cancelling" + ellipsis, theme::warn);
            return;
        }
        finish (false);
    }

    void finishing (bool) override
    {
        chooser.reset();
        if (running) engine.cancelExport(); // the editor is going away
        running = false;
        stopTimer();
    }

    static inline const std::array<double, 5> rates { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };

    Form form;
    juce::ComboBox source, range, format, rate, depth;
    double progress = 0.0;
    juce::ProgressBar progressBar;
    TextLine status;
    std::unique_ptr<juce::FileChooser> chooser;
    std::vector<ExportOptions> queue;
    int current = 0, total = 1;
    bool running = false, cancelled = false, done = false;
};
} // namespace

void showExportDialog (AppContext& ctx, juce::Component* anchor)
{
    if (auto* open = findDialog (ctx, "export"))
    {
        open->toFront (true);
        return;
    }
    showDialog (ctx, std::make_unique<ExportPanel> (ctx), anchor);
}

bool isExportDialogOpen (AppContext& ctx) { return findDialog (ctx, "export") != nullptr; }
} // namespace vm::ui
