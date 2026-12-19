// Engine: everything between the model and the outside world. Owns the Session and runs import, analysis,
// rendering, playback, transfer recording, project files and export.
#pragma once
#include "AudioEpoch.h"
#include "Export.h"
#include "ProjectFile.h"
#include "RenderCache.h"
#include "Session.h"
#include "TransferRecorder.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <array>
#include <deque>
#include <functional>
#include <optional>

namespace vm
{
/** A background job shown to the user (see Engine::jobs()). */
struct JobInfo
{
    enum class Kind
    {
        Import,     // load a file into a new track, then analyse it
        Analysis,   // analyse a track that has audio but no analysis yet
        Reanalysis, // analyse a track again with another algorithm
        Transfer    // merge a recorded pass into a track and analyse it
    };
    enum class Stage { Queued, Loading, Analysing };

    std::uint64_t id = 0;
    Kind kind = Kind::Import;
    Stage stage = Stage::Queued;
    TrackId track = 0;   // 0 while an import has not created its track yet
    juce::String name;   // file or track name
    float progress = 0;  // 0..1 of the current stage
};

/** Peak output levels since the last call that asked to reset them. Linear gain, 1.0 = full scale. */
struct OutputLevels
{
    float peakLeft = 0.0f;
    float peakRight = 0.0f;
};

/**
    One Engine per plugin instance / standalone app. It owns the Session (document + editing state) and keeps
    the audio in step with it.

    THREADING
      - Message thread: everything, unless a function says otherwise. The UI talks to the engine and its
        session only from the message thread and gets all callbacks (SessionListener) there.
      - Audio thread: process() only (plus prepare() / release(), which hosts call while processing is
        stopped). process() takes no locks, allocates nothing and never waits for other threads.
      - Any thread: the functions marked "any thread" (transport, levels, progress queries).
      - Background threads (analysis worker, render workers, export) are internal.

    The engine polls its background work in update(). With Options::autoUpdate (default) a timer calls it 30
    times a second; without (tests, command line tool) the owner calls update() itself.

    WHAT HAPPENS WHEN
      - importFile(): the file is loaded in the background, a track is added (undo step "Import <name>"), the
        analysis runs in the background (jobs(), analysisProgressChanged), and when it finishes the notes
        appear (documentChanged, kind Amend) and the first render starts.
      - Any track that has audio but no analysis (e.g. after loading a project saved during an analysis) is
        analysed automatically.
      - Every document change (Session::perform, gestures, undo, redo) re-renders the affected audio in the
        background; playback uses the previous audio of a range until the new audio is ready.
*/
class Engine : private juce::Timer
{
public:
    struct Options
    {
        bool autoUpdate = true; // run update() from a timer (needs a message loop)
        int renderThreads = 0;  // 0 = pick from the number of CPU cores
        /** A plugin instance: isHosted() is true from the start, before the host has called process(). */
        bool hosted = false;
        /** Milliseconds of a monotonic clock, for the host watchdog (see process()). Must be safe to call on
            the audio thread. nullptr = juce::Time::getMillisecondCounterHiRes. For tests. */
        double (*clock)() = nullptr;
        /** Tests only: called by the host watchdog (in update()) after it has found the host idle and before it
            ends the take, to simulate a host call that comes in at that moment. */
        std::function<void()> watchdogIdleHook;
        /** Tests only: called on the message thread by a load deferred from loadState() after it has checked that
            it is still the latest load and before it applies it, to simulate a host giving another state then. */
        std::function<void()> deferredLoadCheckedHook;
    };

    Engine();
    explicit Engine (const Options&);
    ~Engine() override;

    /** The document and editing state. Message thread. */
    Session& session() noexcept { return theSession; }
    const Session& session() const noexcept { return theSession; }
    const Document& document() const noexcept { return theSession.document(); }

    /** Message thread. Collects results of background work and sends the pending listener callbacks. Called by
        the engine's timer unless Options::autoUpdate is false. */
    void update();

    // ---- import and analysis (message thread) ----------------------------------------------------

    /** Queues a file (WAV, AIFF, FLAC, OGG, MP3) for import into a new track. Returns the job id. Several
        imports may be queued; they run one after another. Errors are reported through lastImportError(). */
    std::uint64_t importFile (const juce::File&);
    /** Adds a track with the given audio at once and queues its analysis. Returns the new track's id. */
    TrackId addTrack (std::shared_ptr<const AudioData>, const juce::String& name, double offset = 0.0);
    /** Analyses a track again with another algorithm. When it finishes, the track's notes are replaced (note
        edits are lost) as one undo step "Change Algorithm". The track stays playable meanwhile. */
    std::uint64_t reanalyse (TrackId, Algorithm);
    /** Cancels a job. A cancelled import leaves no track; a cancelled first analysis leaves the track
        without notes (and silent) until reanalyse() is called for it. */
    void cancelJob (std::uint64_t jobId);
    void cancelAllJobs();
    /** Jobs that are queued or running, in order. */
    std::vector<JobInfo> jobs() const;
    bool isAnalysing() const { return ! activeJobs.empty(); }
    /** True while the track's audio is waiting for or undergoing its (first, re- or transfer) analysis. */
    bool isTrackBusy (TrackId) const;
    /** Message of the most recent failed import ("" if the last one succeeded). */
    juce::String lastImportError() const { return importError; }
    /** Number of imports that have failed so far. lastImportError() keeps its text until an import succeeds, so
        compare this count to tell a new failure from an old one. */
    int importErrorCount() const noexcept { return importErrors; }

    // ---- rendering ---------------------------------------------------------------------------------

    /** Blocks of audio (and sources) still to be rendered; 0 = playback matches the document. Any thread. */
    int pendingRenderWork() const noexcept { return renderer.pendingWork(); }
    /** Tests only: holds the render workers (scheduled work stays pending) until called with false. */
    void pauseRenderingForTests (bool shouldPause) { renderer.setPaused (shouldPause); }
    /** Blocks the caller until all rendering is done (or the timeout passed). Not for the audio thread;
        meant for tests and offline tools. Returns true if everything is rendered. */
    bool waitForRenders (int timeoutMs) { return renderer.waitUntilIdle (timeoutMs); }
    /** Copies rendered audio of a track from the cache: timeline samples at sampleRate(), cache channels
        (1 or 2). For tests and displays of the edited waveform. Any non-audio thread. */
    bool readRenderedAudio (TrackId id, std::int64_t startSample, int numSamples, std::vector<std::vector<float>>& out) const
    {
        return renderer.read (id, startSample, numSamples, out);
    }

    // ---- transport (any thread unless noted) ---------------------------------------------------------

    /** Starts the engine's own transport at position(). Ignored while a host is playing. Stops by itself at
        the end of the document unless cycling.
        In a plugin the own transport can only run while the host keeps calling process() with its transport
        stopped (most hosts do; Logic does not for a track that is not live). If the host is not processing,
        play() does nothing and localPlayRefusals() counts up, so the UI can explain why; the same happens when
        the host stops processing while the own transport runs. */
    void play();
    void stop();
    void togglePlay() { isPlaying() ? stop() : play(); }
    /** True while the engine's own transport runs. */
    bool isPlaying() const noexcept { return playing.load(); }
    /** True while audio is moving: own transport or host playback. */
    bool isRunning() const noexcept { return isPlaying() || isHostPlaying(); }
    /** Plugin: true if the host has called process() recently (or is inside it). Any thread. */
    bool isHostProcessing() const noexcept;
    /** True if a Play / Stop of the own transport would do something now: it runs (stop), or play() would start
        it, i.e. no host is playing and, in a plugin, the host is processing. The UI enables Play / Stop with it,
        so that otherwise the transport keys go to the host. Changes are announced with transportChanged(). Any thread. */
    bool canPlayLocally() const noexcept { return isPlaying() || (! isHostPlaying() && (! isHosted() || isHostProcessing())); }
    /** Counts the times the own transport could not run because the host is not processing (see play()). Any thread. */
    std::uint32_t localPlayRefusals() const noexcept { return playRefusals.load(); }
    /** Moves the playhead (seconds). While a host plays, the host's position wins. */
    void locate (double seconds);
    /** Playhead in seconds on the document timeline. Poll it from a UI timer; it is not sent to listeners. */
    double position() const noexcept;

    void setCycleEnabled (bool);
    bool isCycleEnabled() const noexcept { return cycleOn.load(); }
    /** Cycle range in seconds. The own transport jumps from end to start while cycling is enabled. */
    void setCycleRange (double start, double end);
    TimeRange cycleRange() const noexcept { return { cycleStart.load(), cycleEnd.load() }; }

    /** Sample rate playback runs at (set by prepare(); 44100 before). */
    double sampleRate() const noexcept { return audioRate.load(); }

    // ---- mix --------------------------------------------------------------------------------------
    // Track gain, pan, mute and solo are fields of vm::Track: change them with Session::perform or a gesture
    // (e.g. a fader drag). They take effect without re-rendering.

    /** Changes the master level at once WITHOUT an undo step (it is still saved with the project): for the values
        in between while a fader is dragged. A UI finishes the drag with commitMasterGainDb(). Message thread. */
    void setMasterGainDb (float db);
    /** Sets the master level as one undo step "Change Master Level" (none if the document already has this
        level). Returns true if a step was recorded. Message thread. */
    bool commitMasterGainDb (float db);
    /** Records the level set with setMasterGainDb() that is not an undo step yet (a UI that defers its commit, e.g.
        while the mouse wheel moves). Call it before an undo / redo so that the undo applies to this change and a late
        commit cannot overwrite what was undone. Returns true if a step was recorded. Message thread. */
    bool commitPendingMasterGainDb();
    /** The level playing now (while a drag is in progress, the dragged value). */
    float masterGainDb() const noexcept { return masterDb.load(); }
    /** True if the existing file is the source audio of a track of the project (an imported file), e.g. to refuse
        exporting over it. Compares file identity, so other spellings of the path (symlinked folders, links, case on
        macOS / Windows) are recognised. */
    bool isProjectSourceFile (const juce::File&) const;
    /** Output peaks since the last call with reset = true. Any thread (one meter should do the resetting). */
    OutputLevels outputLevels (bool reset = true) noexcept;

    /** Plays the rendered audio of one note once, on top of whatever else plays (for clicks on a note and
        while dragging it: call it again after an edit to hear the result). Message thread. */
    void auditionNote (TrackId, NoteId);
    /** Same for any timeline range of a track. */
    void auditionRange (TrackId, double startSeconds, double endSeconds);
    void stopAudition();

    // ---- plugin "transfer" ----------------------------------------------------------------------------

    /** Arms / disarms the transfer: while armed and the host plays, the plugin's input is recorded into the
        active track at the host's timeline position (a new track if there is none). Each uninterrupted stretch
        of input is a pass; every pass is analysed and appears as the undo step "Transfer".

        A "take" is one host playback with the transfer armed. When it ends the transfer disarms by itself, so
        that the next playback plays the edits instead of recording over them. A take ends when
          - a block arrives with the host stopped, or
          - the host stops calling process() for a while (host watchdog, run by update()): hosts such as Logic
            stop processing an effect on a track without regions under the playhead, so the "stopped" block
            may never come. If the host was in fact still playing and calls process() again at the position
            that continued playback would have reached (e.g. the next region of the track), the take goes on:
            the transfer re-arms itself and records that too. A new playback (any other position) does not.
          - release() is called (like the watchdog: hosts also re-prepare during playback, so if the next block
            is where that playback has got to, the take goes on), or
          - a project is loaded (loadState, loadProject, newProject).
        Loading a project also drops passes that were recorded before it and not yet merged.
        Only realtime playback records (R1b-06): an offline bounce or freeze (process()'s nonRealtime) plays the
        edits as if the transfer were disarmed, records nothing and leaves the transfer armed (see
        armedOfflineBounceBlocks()). Any thread. */
    void setTransferArmed (bool);
    bool isTransferArmed() const noexcept { return transferArmed.load(); }
    /** Counts the blocks of offline bounces that ran with the transfer armed (and so recorded nothing): while it
        goes up, and for a while after, the UI tells the user to transfer in realtime instead. Any thread. */
    std::uint32_t armedOfflineBounceBlocks() const noexcept { return armedBounceBlocks.load(); }
    /** True while input is being recorded. Any thread. */
    bool isRecording() const noexcept { return recordingNow.load(); }
    /** True if process() is being driven by a host transport (plugin), false for the standalone. Any thread. */
    bool isHosted() const noexcept { return hosted.load(); }
    bool isHostPlaying() const noexcept { return hostPlayingNow.load(); }

    /** What the last finished transfer did, for the UI. Message thread. */
    struct TransferNotice
    {
        std::uint64_t serial = 0;     // counts finished transfers
        int replacedEditedNotes = 0;  // edited notes whose audio was recorded over (Undo brings them back)
    };
    TransferNotice lastTransferNotice() const noexcept { return transferNotice; }

    /** Host match check. Where the plugin plays its edits instead of its input, the input should be the audio
        that was transferred there (the host plays the same region at the same place). While the host plays,
        the audio thread compares the two: both low-passed at 1.5 kHz (so a sample or two of misalignment, a
        high-pass or a little noise do not matter), correlation over windows of 20 ms where both are louder
        than -60 dBFS (so host gain, region gain and fades do not matter; quiet stretches count for nothing). The
        correlation is signed: a polarity flip before the plugin (a flipped region, a phase-invert plugin) is
        judged as other audio and passes through (|correlation| would call stretches of a moved sustained vowel
        the same audio). Where they clearly differ (the region was moved, replaced or muted in the host, ...) the input
        passes through instead, so the host's audio is heard unedited rather than old audio or silence. The
        verdict is kept per half second of the timeline: a playback that starts there starts with it (while
        playing on, the latest evidence counts). Each place where that starts is reported here; the edits come
        back by themselves where the input matches again (the region was moved back).
        Where the transferred audio is loud and the host's input is far quieter (more than 50 dB, e.g. the region
        moved away and a plugin before VibeMelo adds a little noise) that is other audio too; where both are quiet
        nothing is judged.
        Hosts that do not call the plugin where the track has no region (Logic) never let it hear a moved region's
        old place. So where the host's input starts after digital silence outside the coverage, its first 2 s are
        compared with the transferred audio at each place where that started after digital silence (a region
        start; the start of the transferred audio counts as one, R4-03): found there, the region was moved (or
        copied) and the place it was transferred at is reported, with heardAtSeconds where it plays now (not if
        that place was already found to differ).
        Under the coverage, where the edits play nothing and the transfer recorded digital silence (around a
        region's edges) while the host plays sound, the host's sound is heard, also with the check off: a moved
        region played anyway meets the edits without a gap of silence (R2-02). Where the edits stop while the
        host's sound clearly goes on (above -60 dBFS), the crossfade ends where they stop, without a dip (R4-02;
        where that is found less than 5 ms before they stop, it begins there at the usual slope and ends just after
        them). It begins before the block where they stop only where the edits carry the sound there (at least half
        as loud as the transferred audio): a muted, deleted or turned-down last note is not played dry.
        A playback start in the host's digital silence (also the host's first call after it skipped the track:
        Logic calls a track only from about half a second before its regions, so "Play Edits Anyway" plays the
        edits of a moved region's old place only from there) fades the edits in over 20 ms (R4-01).
        An offline render that goes on from matching audio into digital silence (a bounce's tail after the end
        of its range, where the host cut the region) passes the input through there but reports nothing and
        keeps no verdict, also where that tail runs on past other transferred regions' places.
        A start at a place where the transferred audio started after digital silence is that region in place and
        is not compared (copies of a region elsewhere in the transfer are not taken for a move).
        Where the input passes through, the same audio brings the edits back only if its lag against the
        transferred audio (the peak of their cross-correlation, within +-0.5 ms) stays put for 80 ms: a fixed
        change (a sample of delay, a low cut, a little noise) keeps it still, audio the host stretches throughout
        (elastic audio switched on for the track) drifts through it; it correlates well here and there and would
        otherwise switch back and forth (R3-06). Clear sound in the host (above -40 dBFS)
        where the transfer recorded only room tone 40 dB below it is other audio as well.
        Limits: there is no check in a session at another sample rate than the transfer; overlapping transferred
        tracks are compared as their sum; the first 20-40 ms of a moved region play the old edits (and 80 ms
        play unedited where it matches again, e.g. at each edge between moved and unmoved parts of a comped take);
        audio the host stretches plays the edits until it is first found to differ (where it barely differs yet,
        near the start of the stretch); a stretch by less than about 0.1 % may come back to the edits now and
        then (its lag drifts too slowly to tell).
        Processing before the plugin that shifts the phase a lot below 1.5 kHz (an all-pass, a chorus) can still
        be judged as other audio. A region cut short in the host is reported only on realtime playback; a moved
        region is found by its content only if playback reaches its start, and only without noise before the
        plugin (its start must follow digital silence) and only if it is among the first 64 transferred starts.
        A playback that starts inside a moved region does not find it there (it needs 10 ms of digital silence
        before the start). A long, strongly curved fade-out added after the transfer may be reported once where
        its gain falls below -50 dB. Any thread. */
    struct HostMismatch
    {
        std::uint32_t serial = 0;     // counts the places where the input was found to differ
        double atSeconds = 0.0;       // timeline position of the latest one
        double heardAtSeconds = -1.0; // >= 0: the audio transferred at atSeconds was heard here instead (moved region)
    };
    HostMismatch hostMismatch() const noexcept
    {
        const auto serial = mismatchSerial.load();
        return { serial, mismatchAt.load(), mismatchHeardAt.load() };
    }
    /** Switches the host match check on (default) or off ("play the edits anyway"). Loading a project switches
        it on again. Message thread. */
    void setHostMatchCheck (bool on);
    bool isHostMatchCheckOn() const noexcept { return matchCheckOn.load(); }
    /** A place where the host plays other audio than was transferred. */
    struct MismatchPlace
    {
        double atSeconds = 0.0;
        double heardAtSeconds = -1.0; // >= 0: the audio transferred at atSeconds plays here (a moved or copied region)
        int places = 1;               // (pendingHostMismatchPlace) places pending in all, this one included ...
        double firstAtSeconds = 0.0;  // ... and the earliest of them on the timeline
    };
    /** The latest mismatch the user has not acknowledged yet, if the check is on: places found while no editor was
        open count too, places near one already acknowledged do not (the same moved region found again on the next
        playback). Every place found since the last call counts, also several found between two calls (R3-06).
        Message thread. */
    std::optional<MismatchPlace> pendingHostMismatchPlace();
    /** pendingHostMismatchPlace()'s atSeconds. Message thread. */
    std::optional<double> pendingHostMismatch();
    /** The user saw the notice (closed it or chose an action): its places are not reported again until a
        project is loaded or the check is switched on again. Message thread. */
    void acknowledgeHostMismatch();

    // ---- audio (see THREADING) ---------------------------------------------------------------------------

    /** Before processing starts and whenever the sample rate or maximum block size changes. */
    void prepare (double sampleRate, int maxBlockSize);
    void release();
    /**
        Audio thread. buffer holds the input and receives the output (1 or 2 channels).
          host == nullptr (standalone): output = the mix while the own transport plays, silence otherwise.
          host != nullptr (plugin): while the host plays, output = the edited audio wherever transferred or
            imported material exists and the input elsewhere (the input everywhere while a transfer is being
            recorded); while the host is stopped, the own transport may play the same way; otherwise the input
            passes through.
        nonRealtime: the caller is an offline bounce; process() then waits for pending renders of the range
        it is about to play (the only case in which it blocks), and an armed transfer does not record.
    */
    void process (juce::AudioBuffer<float>& buffer, const HostTransport* host, bool nonRealtime = false);
    /** Audio thread: the host bypasses the plugin for this block (its input passes through untouched, process()
        is not called). Whatever was playing is over: the next process() starts afresh instead of fading out or
        continuing audio from before the bypass, and an audition that was asked for is dropped. */
    void processBypassed() noexcept;

    // ---- project (message thread unless noted) -----------------------------------------------------------

    /** The whole project as one blob (see ProjectFile.h). Any thread: off the message thread it uses the copy
        of the state published at the last document change (during a gesture, at most 250 ms old). A state
        given to loadState() that the message thread has not applied yet is what is saved, on any thread. */
    void saveState (juce::MemoryBlock& dest);
    /** Replaces the project by a saved one. Off the message thread the load is deferred to the message thread
        (saveState() returns the loaded state at once). Loading never counts as a change for the host (see
        setHostStateChangedCallback). */
    juce::Result loadState (const void* data, std::size_t size);

    /** Plugin: called (message thread, from update()) when the state the host would save has changed, so the
        host can mark its project as modified and autosave it (R1b-05). Debounced: not during a drag (unless it
        rests for a second, in case its mouse-up never comes), at most about once a second while changes keep
        coming, and never for a loaded project (loadState, loadProject, newProject) or for the host tempo that
        the engine follows. Asking for the state (saveState) never triggers it. Message thread. */
    void setHostStateChangedCallback (std::function<void()> fn) { hostStateChanged = std::move (fn); }

    /** Saves to a .vibemelo file and makes it the project file; clears the dirty flag. */
    juce::Result saveProject (const juce::File&);
    /** Loads a .vibemelo file. On failure the current project is kept. */
    juce::Result loadProject (const juce::File&);
    /** Starts an empty project. */
    void newProject();
    /** File of the last successful saveProject / loadProject; empty for an unsaved project. */
    juce::File projectFile() const { return currentFile; }
    /** Unsaved changes? (Same as Session::isDirty.) */
    bool isDirty() const noexcept { return theSession.isDirty(); }
    /** Snapshot of everything that would be saved. */
    ProjectData projectData() const;

    // ---- export (message thread) ---------------------------------------------------------------------------

    /** Renders the current document to a file in the background. One export at a time: returns false if one
        is running. Listeners get exportProgressChanged at once (from inside this call), while it runs and once
        when it has finished, however short the export is. */
    bool startExport (const ExportOptions&);
    void cancelExport();
    bool isExporting() const noexcept { return exportRunning.load(); }
    float exportProgress() const noexcept { return exportProgressValue.load(); }
    /** Result of the last finished export. */
    juce::Result lastExportResult() const { return exportResult; }

private:
    struct Job;
    struct MixSnapshot;
    struct TrackMixState;
    struct Audition;
    struct PassAssembly;

    void timerCallback() override { update(); }
    void documentChanged (const DocumentChange&);
    void rebuildSnapshot();
    const std::vector<std::int64_t>& onsetsOf (const std::shared_ptr<const AudioData>&);
    void queueMissingAnalyses();
    std::shared_ptr<Job> addJob (std::shared_ptr<Job>);
    void workerRun();
    void handleJobEvents();
    void finishJob (const std::shared_ptr<Job>&);
    void finishAnalysis (Job&);
    void finishReanalysis (Job&);
    void finishTransfer (const std::shared_ptr<Job>&);
    void removeJob (const std::shared_ptr<Job>&);
    void collectRecordedPasses();
    void submitPass (PassAssembly&);
    void followHostTempo();
    void notifyHostStateChanged (double nowMs);
    void publishState();
    void checkHostWatchdog();
    double hostTimeoutMs() const noexcept;
    double now() const noexcept { return clock != nullptr ? clock() : juce::Time::getMillisecondCounterHiRes(); }
    void endTake (bool hostMayStillPlay);
    void takeRecorderBlocking() noexcept;
    void applyProject (ProjectData);
    void applyLoadedProject (ProjectData); // applyProject() once pendingLoad has been dealt with
    void applySampleRate();
    void notifyTransport();
    void processChunk (float* out0, float* out1, int n, const HostTransport* host, std::int64_t hostPos, const MixSnapshot* snap,
                       bool ownsRecorder, double nowMs, bool nonRealtime);
    void mixSegment (const MixSnapshot&, std::int64_t pos, int n, int offsetInChunk, int chunkLength) noexcept;
    struct MatchState;
    MatchState& matchStateFor (std::int64_t cell, std::uint64_t serial, std::int64_t pos) noexcept;
    bool checkHostMatch (MatchState&, const float* in0, const float* in1, const float* reference, const float* known, int n,
                         std::int64_t pos, bool nonRealtime) noexcept;
    void handOverInSilence (const MixSnapshot&, const float* in0, const float* in1, const float* mixLeft, const float* mixRight,
                            const float* reference, float* cover, float* ceiling, int n, std::int64_t pos) noexcept;
    void probeMovedAudio (const MixSnapshot&, const float* in0, const float* in1, int n, std::int64_t pos) noexcept;
    void reportMismatch (double atSeconds, double heardAtSeconds) noexcept;

    // message thread
    Session theSession;
    AudioEpoch epoch;
    SourceCache sourceCache;
    RenderManager renderer;
    AudioBlobCache blobCache;
    std::map<TrackId, std::shared_ptr<TrackMixState>> mixStates;
    std::vector<std::shared_ptr<Job>> activeJobs;
    std::set<TrackId> analysisCancelled;
    std::uint64_t nextJobId = 1;
    juce::String importError;
    int importErrors = 0;
    juce::File currentFile;
    std::unique_ptr<PassAssembly> assembly;
    std::uint64_t discardPassesUpTo = 0; // passes with these ids were recorded before a project load
    TransferNotice transferNotice;
    double lastGesturePublish = 0.0;
    // host "state changed" notifications (see setHostStateChangedCallback)
    std::function<void()> hostStateChanged;
    std::uint64_t stateRevision = 0, notifiedRevision = 0; // counts document changes the host should hear of
    double lastStateChangeMs = 0.0, lastHostNotifyMs = -1.0e300;
    bool followingHostTempo = false; // a change that only follows the host is not news for it
    std::uint64_t auditionSerial = 0;
    std::vector<std::pair<const void*, std::int64_t>> referenceKey; // see MixSnapshot::referenceSerial
    std::uint64_t referenceSerial = 0;
    std::uint32_t mismatchPolled = 0;             // mismatchSerial seen by pendingHostMismatch
    std::vector<MismatchPlace> mismatchPending;
    std::vector<double> mismatchAcknowledged; // places (seconds)
    // per transferred audio: the frames where it starts after digital silence (see probeMovedAudio)
    std::deque<std::pair<std::shared_ptr<const AudioData>, std::vector<std::int64_t>>> onsetCache;
    int colourIndex = 0;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);

    // last values sent to listeners
    bool sentPlaying = false, sentHostPlaying = false, sentRecording = false, sentArmed = false, sentHosted = false, sentCycle = false,
         sentHostProcessing = false;
    int sentPending = 0;
    std::uint64_t sentRenderCounter = 0;
    float sentJobProgress = -1.0f, sentExportProgress = -1.0f;
    bool sentExporting = false;

    // analysis worker
    std::thread worker;
    std::mutex jobMutex;
    std::condition_variable jobWake;
    std::deque<std::shared_ptr<Job>> jobQueue;                        // guarded by jobMutex
    std::vector<std::pair<std::shared_ptr<Job>, bool>> jobEvents;     // (job, finished?) guarded by jobMutex
    bool workerQuit = false;

    // state published for saveState() off the message thread
    std::mutex publishedMutex;
    std::shared_ptr<const ProjectData> published;
    bool publishedStale = true;
    std::shared_ptr<ProjectData> pendingLoad; // given to loadState off the message thread, not applied yet

    // export
    std::thread exportThread;
    std::atomic<bool> exportRunning { false }, exportCancel { false }, exportDone { false };
    std::atomic<float> exportProgressValue { 0.0f };
    juce::Result exportResult = juce::Result::ok();
    juce::Result exportThreadResult = juce::Result::ok();

    // shared with the audio thread (atomics / epoch-protected pointers)
    std::atomic<MixSnapshot*> snapshot { nullptr };
    std::atomic<Audition*> audition { nullptr };
    std::atomic<double> audioRate { 44100.0 };
    std::atomic<bool> rateDirty { false };
    std::atomic<bool> playing { false }, cycleOn { false }, transferArmed { false };
    std::atomic<bool> hosted { false }, hostPlayingNow { false }, recordingNow { false };
    std::atomic<double> cycleStart { 0.0 }, cycleEnd { 0.0 };
    std::atomic<double> positionSeconds { 0.0 }, pendingLocate;
    std::atomic<float> masterDb { 0.0f };
    std::atomic<float> peakLeft { 0.0f }, peakRight { 0.0f };
    std::atomic<double> hostBpm { 0.0 };
    std::atomic<std::uint64_t> armSerial { 0 };    // counts setTransferArmed calls
    std::atomic<std::uint32_t> playRefusals { 0 };
    std::atomic<std::uint32_t> armedBounceBlocks { 0 };
    std::atomic<double> lastProcessMs { -1.0e300 }; // clock() when process() last returned
    std::atomic<std::uint64_t> processCalls { 0 };  // counts process() calls (at their start)
    std::atomic<bool> takeActive { false };         // take.active, readable without owning the recorder
    std::function<void()> watchdogIdleHook;
    std::function<void()> deferredLoadCheckedHook;
    std::atomic<double> lastBlockMs { 0.0 };        // duration of the last block
    double (*clock)() = nullptr;
    /** Who may use the recorder and the take state: 0 nobody, 1 the audio thread (inside process()), 2 another
        thread ending a take. The audio thread never waits for it: if it is taken it skips recording a block. */
    std::atomic<int> recorderOwner { 0 };
    std::atomic<int> hostSigNum { 0 }, hostSigDen { 0 };
    std::atomic<bool> matchCheckOn { true };
    std::atomic<std::uint32_t> mismatchSerial { 0 };
    std::atomic<double> mismatchAt { 0.0 }, mismatchHeardAt { -1.0 };
    struct MismatchLogEntry
    {
        std::atomic<double> at { 0.0 }, heardAt { -1.0 };
    };
    std::array<MismatchLogEntry, 64> mismatchLog; // the latest reports, at mismatchSerial % size (written by the audio thread)
    static_assert (std::atomic<double>::is_always_lock_free, "mismatchAt is stored on the audio thread");
    TransferRecorder recorder;

    // take state (owned with the recorder, see recorderOwner)
    struct Take
    {
        bool active = false;          // something was recorded since the transfer was armed
        std::uint64_t serial = 0;     // armSerial while recording
        // a take ended by the watchdog may go on if the host was in fact still playing (see setTransferArmed)
        bool resumable = false;
        std::uint64_t resumeSerial = 0;
        std::int64_t lastEnd = 0;     // timeline sample after the last recorded block
        double lastWallMs = 0.0;      // clock() when it was recorded
    } take;

    // audio thread only
    juce::HeapBlock<float> scratch;
    int scratchSize = 0;
    int aheadSize = 0; // samples of the edits and the transferred audio read ahead (see handOverInSilence; in scratch)
    std::int64_t playPos = 0;
    bool renderCut = false; // an offline render that goes on without a jump is cut (see checkHostMatch)
    int slowStartLeft = 0;  // samples left of a playback start's slow fade-in of the edits (see processChunk)
    std::int64_t lastHostIdlePos = std::numeric_limits<std::int64_t>::min();
    bool wasActive = false;
    float coverState = 0.0f, masterCurrent = -1.0f;
    std::uint64_t auditionPlaying = 0;
    std::int64_t auditionPos = 0;
    float lastCoverTarget = 0.0f; // cover of the last sample played (for the fade when the host stops)
    void dropPlaybackState() noexcept;

    /** Host match check: the verdict for one cell of the timeline (audio thread only). */
    struct MatchState
    {
        std::int64_t cell = -1;   // key: timeline sample / matchCellSamples (-1 = free)
        std::uint64_t serial = 0; // MixSnapshot::referenceSerial it was judged against
        std::uint64_t lastUse = 0;
        bool mismatch = false;    // the input passes through
    };
    /** Host match check: the evidence of the samples just checked (audio thread only). Reset where the checked
        samples are not continuous (a seek, a stretch outside the coverage). */
    struct MatchStream
    {
        std::int64_t nextPos = -1;
        std::uint64_t serial = 0;
        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0; // low-pass states (input, reference)
        double sxx = 0.0, syy = 0.0, sxy = 0.0;
        double recorded = 0.0; // samples of the window where the reference was recorded
        int count = 0;
        int mismatchRun = 0;
        // Cross-correlation of the input with the reference at lags -matchLag..matchLag (see checkHostMatch): the
        // input is taken matchLag samples late, so every lag needs only reference samples already seen.
        static constexpr int maxLag = 48;
        std::array<double, 2 * maxLag + 1> sxyLag {};          // of the window, at lag index j (lag j - matchLag)
        std::array<double, 2 * (2 * maxLag + 1)> yRecent {};    // low-passed reference, twice (no wrap when read)
        std::array<double, 2 * maxLag + 1> xRecent {};         // low-passed input (index as yRecent)
        int recentAt = 0;
        int lagRun = 0; // where the input passes through: same windows in a row whose peak lags lie within ...
        double runLagLow = 0.0, runLagHigh = 0.0; // ... these (samples)
        bool sameSeen = false; // a window said "same audio" ...
        int differentSinceSame = 0; // ... and this many said "different" since
        bool cut = false;      // an offline render went on from matching audio into digital silence (see checkHostMatch)
        bool mismatch = false; // verdict of the samples just checked
    };
    /** Where the edits play nothing and the transfer recorded digital silence, the host's sound is heard (see
        handOverInSilence; audio thread only). */
    struct Handover
    {
        static constexpr int run = 32; // samples: that long quiet (sound) counts
        std::int64_t nextPos = -1;
        int quietRun = 0, sinceSound = 1 << 30;
        bool handing = false; // the host's sound is let through
        // a crossfade before the edits stop at quietAt: cover is capped by (rampEnd - p) / rampLength over
        // [rampEnd - rampLength, quietAt) (0 from rampEnd on); it may begin blocks before (timeline samples)
        std::int64_t quietAt = -1, rampEnd = -1, rampLength = 0;
        // no hand-over starts before this (the samples ahead were read and none was quiet) ...
        std::int64_t noStartBefore = -1;
        const void* noStartSnapshot = nullptr; // ... with this snapshot
        int historyAt = 0, historyCount = 0; // the ring of the transferred audio before nextPos (in scratch)
    };
    /** Looks for the transferred audio where the host's input starts outside the coverage (see probeMovedAudio;
        audio thread only). */
    struct Probe
    {
        static constexpr int maxCandidates = 64;
        struct Candidate
        {
            std::int64_t at = 0;    // timeline sample where the transferred audio started after silence
            std::uint32_t reference = 0;
            double y1 = 0.0, y2 = 0.0, syy = 0.0, sxy = 0.0;
            int same = 0;
            bool live = false;
        };
        std::int64_t nextPos = -1, start = 0;
        std::uint64_t serial = 0;
        int zeros = 0;          // digital silence before nextPos (samples)
        bool active = false;
        bool found = false;     // a moved region was found in this playback ...
        std::int64_t foundShift = 0; // ... moved by this much
        int length = 0, count = 0, live = 0;
        double x1 = 0.0, x2 = 0.0, sxx = 0.0;
        std::array<Candidate, maxCandidates> candidates {};
    };
    std::array<MatchState, 256> matchStates {};
    MatchStream matchStream;
    Handover handover;
    Probe probe;
    std::uint64_t matchUse = 0;
    std::int64_t matchCellSamples = 22050;
    int matchWindow = 882;
    double matchLowpass = 0.2; // one-pole coefficient
    int matchLag = 22;              // samples (<= MatchStream::maxLag)
    double matchLagTolerance = 3.0; // samples

    JUCE_DECLARE_NON_COPYABLE (Engine)
};
} // namespace vm
