#include "Engine.h"
#include "Core/Analysis/Activity.h"
#include "Core/Analysis/Analysis.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>

namespace vm
{
namespace
{
// Track colours handed out to new tracks (ARGB), VibeMelo's own palette.
constexpr std::uint32_t trackColours[] = { 0xff35d0ba, 0xff60a5fa, 0xffa78bfa, 0xfff472b6, 0xfffbbf24, 0xff86efac, 0xfffb923c, 0xff94a3b8 };

constexpr double nan = std::numeric_limits<double>::quiet_NaN();
// host "state changed" notifications: at most one per this many ms; a drag counts once it rests this long
constexpr double hostNotifyIntervalMs = 1000.0;

int defaultRenderThreads()
{
    const int cores = int (std::thread::hardware_concurrency());
    return std::clamp (cores / 2, 1, 4);
}

std::shared_ptr<const AudioData> resampled (const std::shared_ptr<const AudioData>& in, double rate)
{
    if (in->sampleRate == rate) return in;
    auto out = std::make_shared<AudioData>();
    out->sampleRate = rate;
    const double ratio = in->sampleRate / rate;
    const auto frames = (std::size_t) std::llround (double (in->numFrames()) / ratio);
    for (const auto& channel : in->channels)
    {
        std::vector<float> padded (channel);
        padded.resize (channel.size() + 16, 0.0f);
        std::vector<float> dst (frames, 0.0f);
        juce::LagrangeInterpolator interpolator;
        const auto available = (std::size_t) (double (channel.size() + 8) / ratio);
        interpolator.process (ratio, padded.data(), dst.data(), int (std::min (frames, available)));
        out->channels.push_back (std::move (dst));
    }
    return out;
}

std::vector<TimeRange> mergedRanges (std::vector<TimeRange> ranges)
{
    std::sort (ranges.begin(), ranges.end(), [] (const TimeRange& a, const TimeRange& b) { return a.start < b.start; });
    std::vector<TimeRange> out;
    for (const auto& r : ranges)
    {
        if (r.isEmpty()) continue;
        if (! out.empty() && r.start <= out.back().end + 0.001) out.back().end = std::max (out.back().end, r.end);
        else out.push_back (r);
    }
    return out;
}

/** ranges minus cut. */
std::vector<TimeRange> withoutRange (const std::vector<TimeRange>& ranges, TimeRange cut)
{
    std::vector<TimeRange> out;
    for (const auto& r : ranges)
    {
        if (r.end <= cut.start || r.start >= cut.end) { out.push_back (r); continue; }
        if (r.start < cut.start) out.push_back ({ r.start, cut.start });
        if (r.end > cut.end) out.push_back ({ cut.end, r.end });
    }
    return out;
}

// ---- host match check (see Engine::processChunk) ----
constexpr double matchWindowSeconds = 0.02; // evidence is judged per window of covered samples
constexpr double matchCellSeconds = 0.5;    // a verdict is kept per cell of the timeline
constexpr double matchLowpassHz = 1500.0;   // both sides are low-passed (twice, one pole): above this, a sample of
                                            // misalignment already decorrelates breaths and sibilants
constexpr double matchLoud = 1.0e-6;        // mean square (-60 dBFS): the correlation is judged only where both sides are louder
constexpr double matchSilent = 1.0e-10;     // mean square (-100 dBFS): this quiet next to a loud other side = different audio
constexpr double matchRho = 0.8;            // |correlation| above this: the same audio (gain and polarity do not matter)
constexpr double mismatchRho = 0.5;         // below this: different audio
constexpr double mismatchNear = 1.0;        // seconds: a mismatch this close to an acknowledged one is not reported again
constexpr int mismatchWindows = 2;          // consecutive different windows before the input is passed through
// Where the input passes through, same windows bring the edits back only if the input's lag against the
// transferred audio (the peak of their cross-correlation) stays put: a fixed change (a delay, a filter, noise)
// keeps it where it is, audio the host stretches (Logic's Flex) drifts through it. A stretched sustained vowel
// correlates well wherever it is a whole number of periods late, which without this would switch back and forth (R3-06).
// (A low cut leads a low note by up to ~0.5 ms, and by less as the note rises: its lag moves a little too.)
constexpr int returnWindows = 4;            // same windows in a row ...
constexpr double returnLagRange = 5.0e-4;   // seconds: ... whose peak lag lies inside +- this ...
constexpr double returnLagDrift = 7.0e-5;   // seconds: ... and moves by at most this much across them
                                            // (a stretch by 0.4 % moves it by 8e-5 s per window, 2.4e-4 s across them)
constexpr double loudOverQuiet = 1.0e-4;    // the input 40 dB above what was recorded ...
constexpr double loudInput = 1.0e-4;        // ... and above -40 dBFS (mean square): other audio
constexpr double mutedRatio = 1.0e-5;       // the input this far (50 dB) below loud transferred audio: other audio
// hand-over in recorded silence (see Engine::handOverInSilence)
constexpr float handoverQuiet = 1.0e-5f;    // |sample| (-100 dBFS): the edits play nothing, nothing was recorded
constexpr int handoverRun = 32;             // samples: that long quiet before the host's sound is let through
constexpr float handoverLoud = 1.0e-3f;     // |sample| (-60 dBFS): the host's sound goes on clearly where the edits end
constexpr int cutWindow = 64;               // samples: transferred audio as loud over this long before its silence: cut
// a playback start (the host's first call there) in digital silence (see processChunk)
constexpr double slowStartSeconds = 0.02;   // the edits fade in from the host's silence over this long
// moved region found by its content (see Engine::probeMovedAudio)
constexpr double probeSilenceSeconds = 0.01; // digital silence before a start
constexpr double denormalFloor = 1.0e-15;     // low-pass states below this are flushed to zero at each window
constexpr double probeSeconds = 2.0;         // the longest the host's audio is compared after a start
constexpr double probeRho = 0.9;             // correlation of the same audio
constexpr int probeSameWindows = 5;          // windows of the same audio (and none different) before it is found
} // namespace

// ---- internal types ----------------------------------------------------------------------------

/** Per-track gain smoothing state. Created on the message thread, then touched by the audio thread only. */
struct Engine::TrackMixState
{
    float left = 0.0f, right = 0.0f;
    bool primed = false;
};

/** Everything the audio thread needs for mixing; immutable, replaced as a whole (see AudioEpoch). */
struct Engine::MixSnapshot
{
    struct Entry
    {
        std::shared_ptr<TrackCache> cache;
        std::shared_ptr<TrackMixState> state;
        float left = 1.0f, right = 1.0f;
    };
    double sampleRate = 44100.0;
    std::vector<Entry> tracks;
    std::vector<std::pair<std::int64_t, std::int64_t>> coverage; // sorted, merged sample ranges where the mix replaces the input
    std::int64_t endSample = 0;

    // Host match check: what the host's input should be under the coverage (the transferred audio, where it was
    // recorded), for the coverage ranges marked in coverageChecked.
    struct Reference
    {
        std::shared_ptr<const AudioData> audio; // at sampleRate
        std::int64_t offset = 0;                // timeline sample of its first frame
    };
    std::vector<Reference> references;
    std::vector<std::pair<std::int64_t, std::int64_t>> recorded; // sorted, merged: their material (recorded there)
    std::vector<std::uint8_t> coverageChecked; // per coverage range
    // per coverage range: bit 0 its start, bit 1 its end is an edge of material (see Engine::processChunk, cover)
    std::vector<std::uint8_t> coverageMaterialEdges;
    std::uint64_t referenceSerial = 0;         // changes whenever references change (or the check is switched on)
    // where the transferred audio starts after digital silence (region starts), sorted (see probeMovedAudio)
    struct Onset
    {
        std::int64_t at = 0;          // timeline sample
        std::uint32_t reference = 0;  // index into references
    };
    std::vector<Onset> onsets;
};

struct Engine::Audition
{
    std::uint64_t serial = 0;
    std::shared_ptr<TrackCache> cache;
    std::int64_t start = 0, end = 0;
    float left = 1.0f, right = 1.0f;
    double requestedMs = 0.0; // Engine::now() when it was asked for
};

/** A recorded pass being put together from the recorder's chunks (message thread). */
struct Engine::PassAssembly
{
    std::int64_t start = 0;
    double sampleRate = 0.0;
    int channels = 0;
    std::vector<std::vector<float>> data;
    bool endedByHostBypass = false; // see TransferRecorder::endPass
};

struct Engine::Job
{
    std::uint64_t id = 0;
    JobInfo::Kind kind = JobInfo::Kind::Import;
    juce::String name;
    juce::File file;
    TrackId track = 0;
    Algorithm algorithm = Algorithm::Melodic;
    std::atomic<int> stage { int (JobInfo::Stage::Queued) };
    std::atomic<float> progress { 0.0f };
    std::atomic<bool> cancel { false };

    std::shared_ptr<const AudioData> audio; // what gets analysed (import: the loaded file; transfer: base + pass)

    // transfer: the track's audio the pass is merged into, as it was when the job was created
    std::shared_ptr<const AudioData> base;
    double baseOffset = 0.0;
    std::vector<TimeRange> baseMaterial;
    std::shared_ptr<const AudioData> pass;
    double passStart = 0.0; // timeline seconds
    bool passEndedByHostBypass = false; // its end may be the host's fade-out into its bypass (R3-03)
    double newOffset = 0.0; // results of the merge
    double sourceShift = 0.0;
    TimeRange replaced;     // source time in the merged audio
    std::vector<TimeRange> replacedAudible; // the audible part of it (see audibleRanges)

    AnalysisResult result;
    TempoEstimate tempo;
    juce::String error;
};

// ---- construction ------------------------------------------------------------------------------

Engine::Engine() : Engine (Options()) {}

Engine::Engine (const Options& options)
    : renderer (epoch, sourceCache, options.renderThreads > 0 ? options.renderThreads : defaultRenderThreads())
{
    pendingLocate.store (nan);
    clock = options.clock;
    watchdogIdleHook = options.watchdogIdleHook;
    deferredLoadCheckedHook = options.deferredLoadCheckedHook;
    hosted.store (options.hosted);
    theSession.engineHook = [this] (const DocumentChange& c) { documentChanged (c); };
    rebuildSnapshot();
    published = std::make_shared<const ProjectData> (projectData());
    worker = std::thread ([this] { workerRun(); });
    if (options.autoUpdate) startTimerHz (30);
}

Engine::~Engine()
{
    stopTimer();
    alive->store (false);
    exportCancel.store (true);
    if (exportThread.joinable()) exportThread.join();
    {
        const std::lock_guard<std::mutex> lock (jobMutex);
        workerQuit = true;
        for (auto& j : activeJobs) j->cancel.store (true);
    }
    jobWake.notify_all();
    if (worker.joinable()) worker.join();
    theSession.engineHook = nullptr;
    // the audio thread no longer runs: free what it was using
    delete snapshot.exchange (nullptr);
    delete audition.exchange (nullptr);
}

// ---- document changes --------------------------------------------------------------------------

void Engine::documentChanged (const DocumentChange& change)
{
    if (change.masterLevelChanged) masterDb.store (theSession.state().masterGainDb);
    renderer.sync (document(), change.ranges, &theSession.state().extras);
    if (! isRunning() && ! change.ranges.empty())
    {
        // render first what the user is working on
        double first = std::numeric_limits<double>::max();
        bool whole = false;
        for (const auto& r : change.ranges)
        {
            first = std::min (first, r.start);
            whole = whole || r.end == std::numeric_limits<double>::max();
        }
        renderer.setPriorityTime (whole ? position() : std::max (0.0, first));
    }
    rebuildSnapshot();
    queueMissingAnalyses();
    if (change.kind == DocumentChange::Kind::Gesture)
        publishedStale = true; // too frequent to copy each time; update() catches up
    else
        publishState();
    // the host is told in update(); a loaded project is what the host already has, a followed host tempo is the host's
    if (change.kind != DocumentChange::Kind::Reset && ! followingHostTempo)
    {
        ++stateRevision;
        lastStateChangeMs = now();
    }
}

void Engine::publishState()
{
    auto data = std::make_shared<const ProjectData> (projectData());
    publishedStale = false;
    const std::lock_guard<std::mutex> lock (publishedMutex);
    if (pendingLoad == nullptr) published = std::move (data); // otherwise the state to be loaded stays published
}

void Engine::notifyHostStateChanged (double nowMs)
{
    if (stateRevision == notifiedRevision) return;
    // not at every mouse move of a drag, but once it rests (its mouse-up may never come, R1-17)
    if (theSession.isGestureActive() && nowMs - lastStateChangeMs < hostNotifyIntervalMs) return;
    if (nowMs - lastHostNotifyMs < hostNotifyIntervalMs) return;
    notifiedRevision = stateRevision;
    lastHostNotifyMs = nowMs;
    if (hostStateChanged) hostStateChanged();
}

/** The frames of `audio` where it starts after digital silence (in all channels), sorted. Cached per audio. Before
    its first frame counts as silence: a transfer that started with the region (played from the region's start, e.g.
    a region at the start of the project) begins with its sound and has no silence before it (R4-03). */
const std::vector<std::int64_t>& Engine::onsetsOf (const std::shared_ptr<const AudioData>& audio)
{
    for (const auto& e : onsetCache)
        if (e.first == audio) return e.second;
    std::vector<std::int64_t> starts;
    const auto silence = std::max<std::int64_t> (1, (std::int64_t) std::llround (probeSilenceSeconds * audio->sampleRate));
    const auto frames = (std::int64_t) audio->numFrames();
    std::int64_t zeros = silence;
    for (std::int64_t i = 0; i < frames; ++i)
    {
        const bool sound = std::any_of (audio->channels.begin(), audio->channels.end(), [i] (const auto& c) { return c[std::size_t (i)] != 0.0f; });
        if (sound && zeros >= silence) starts.push_back (i);
        zeros = sound ? 0 : zeros + 1;
    }
    onsetCache.emplace_back (audio, std::move (starts));
    return onsetCache.back().second;
}

void Engine::rebuildSnapshot()
{
    const auto& state = theSession.state();
    const auto& doc = state.doc;
    const double sr = renderer.sampleRate();
    auto snap = std::make_unique<MixSnapshot>();
    snap->sampleRate = sr;
    const bool anySolo = anyTrackSoloed (doc);
    std::vector<TimeRange> covered, recorded, materialRanges;
    for (const auto& t : doc.tracks)
    {
        MixSnapshot::Entry e;
        e.cache = renderer.cacheFor (t.id);
        if (e.cache == nullptr) continue;
        auto& mixState = mixStates[t.id];
        if (mixState == nullptr) mixState = std::make_shared<TrackMixState>();
        e.state = mixState;
        const auto g = trackMixGain (t, anySolo);
        e.left = g.left;
        e.right = g.right;
        snap->tracks.push_back (std::move (e));
        if (t.pitch == nullptr) continue;

        // The mix replaces the input where material exists, where moved notes play (also outside the material,
        // e.g. a note moved past its end) and where audio was taken away (a moved note's old place, deleted audio).
        // Notes in place need nothing more: their audio is material (an analysed note may reach a little past the
        // recorded audio; covering that would cut into the host's audio next to a pass).
        for (const auto& m : state.materialOnTimeline (t))
        {
            covered.push_back (m);
            materialRanges.push_back (m);
        }
        constexpr double pad = 0.01; // more than half the renderer's crossfade: the cover ramp lies outside it
        for (const auto& n : t.notes)
            if (n.start != n.srcStart + t.offset || n.end != n.srcEnd + t.offset)
            {
                covered.push_back ({ n.start - pad, n.end + pad });
                covered.push_back ({ n.srcStart + t.offset - pad, n.srcEnd + t.offset + pad });
            }
        for (const auto& x : t.removedSource) covered.push_back ({ x.start + t.offset, x.end + t.offset });

        // Transferred audio is what the host plays into the plugin there: the audio thread compares the two.
        const auto* extra = theSession.trackExtra (t.id);
        if (t.audio != nullptr && t.audio->sampleRate == sr && t.audio->numFrames() > 0 && extra != nullptr
            && ! extra->material.empty() && extra->sourceFile.isEmpty())
        {
            snap->references.push_back ({ t.audio, (std::int64_t) std::llround (t.offset * sr) });
            const auto& reference = snap->references.back();
            const auto& starts = onsetsOf (reference.audio);
            for (const auto& m : state.materialOnTimeline (t))
            {
                recorded.push_back (m);
                // the starts in its material (or shortly before: material begins 50 ms before the audible sound)
                const auto from = (std::int64_t) std::llround ((m.start - 0.3) * sr) - reference.offset;
                const auto to = (std::int64_t) std::llround (m.end * sr) - reference.offset;
                for (auto it = std::lower_bound (starts.begin(), starts.end(), from); it != starts.end() && *it < to; ++it)
                    snap->onsets.push_back ({ *it + reference.offset, std::uint32_t (snap->references.size() - 1) });
            }
        }
    }
    std::sort (snap->onsets.begin(), snap->onsets.end(), [] (const auto& a, const auto& b) { return a.at < b.at; });
    snap->onsets.erase (std::unique (snap->onsets.begin(), snap->onsets.end(),
                                     [] (const auto& a, const auto& b) { return a.at == b.at && a.reference == b.reference; }),
                        snap->onsets.end());
    if (snap->onsets.size() > std::size_t (Probe::maxCandidates)) snap->onsets.resize (std::size_t (Probe::maxCandidates));
    // forget the starts of audio that is no longer transferred
    onsetCache.erase (std::remove_if (onsetCache.begin(), onsetCache.end(), [&] (const auto& e)
    {
        return std::none_of (snap->references.begin(), snap->references.end(), [&] (const auto& r) { return r.audio == e.first; });
    }), onsetCache.end());
    for (const auto& r : mergedRanges (std::move (recorded)))
        snap->recorded.emplace_back ((std::int64_t) std::llround (r.start * sr), (std::int64_t) std::llround (r.end * sr));
    for (const auto& r : mergedRanges (std::move (covered)))
    {
        const auto a = (std::int64_t) std::llround (std::max (0.0, r.start) * sr), b = (std::int64_t) std::llround (r.end * sr);
        if (b <= a) continue;
        snap->coverage.emplace_back (a, b);
        const auto isEdge = [&] (std::int64_t x, bool start)
        {
            return std::any_of (materialRanges.begin(), materialRanges.end(), [&] (const TimeRange& m)
            {
                return std::abs ((std::int64_t) std::llround ((start ? std::max (0.0, m.start) : m.end) * sr) - x) <= 1;
            });
        };
        snap->coverageMaterialEdges.push_back (std::uint8_t ((isEdge (a, true) ? 1 : 0) | (isEdge (b, false) ? 2 : 0)));
        snap->coverageChecked.push_back (std::any_of (snap->references.begin(), snap->references.end(), [&] (const MixSnapshot::Reference& x)
        {
            return a < x.offset + (std::int64_t) x.audio->numFrames() && b > x.offset;
        }) ? 1 : 0);
    }
    snap->endSample = (std::int64_t) std::ceil (doc.endTime() * sr);

    // a new serial when the audio to compare with changes: the audio thread then forgets its verdicts
    std::vector<std::pair<const void*, std::int64_t>> key;
    for (const auto& r : snap->references) key.emplace_back (r.audio.get(), r.offset);
    if (key != referenceKey)
    {
        referenceKey = std::move (key);
        ++referenceSerial;
    }
    snap->referenceSerial = referenceSerial;

    for (auto it = mixStates.begin(); it != mixStates.end();)
        it = doc.findTrack (it->first) == nullptr ? mixStates.erase (it) : std::next (it);

    epoch.retire (snapshot.exchange (snap.release()));
}

void Engine::applySampleRate()
{
    if (! rateDirty.exchange (false)) return;
    renderer.setSampleRate (audioRate.load());
    rebuildSnapshot();
}

// ---- jobs --------------------------------------------------------------------------------------

std::shared_ptr<Engine::Job> Engine::addJob (std::shared_ptr<Job> job)
{
    job->id = nextJobId++;
    activeJobs.push_back (job);
    {
        const std::lock_guard<std::mutex> lock (jobMutex);
        jobQueue.push_back (job);
    }
    jobWake.notify_all();
    theSession.notify ([] (SessionListener& l) { l.analysisProgressChanged(); });
    return job;
}

void Engine::removeJob (const std::shared_ptr<Job>& job)
{
    activeJobs.erase (std::remove (activeJobs.begin(), activeJobs.end(), job), activeJobs.end());
    theSession.notify ([] (SessionListener& l) { l.analysisProgressChanged(); });
}

void Engine::queueMissingAnalyses()
{
    for (const auto& t : document().tracks)
    {
        if (t.audio == nullptr || t.pitch != nullptr || analysisCancelled.count (t.id) != 0) continue;
        const bool covered = std::any_of (activeJobs.begin(), activeJobs.end(), [&] (const std::shared_ptr<Job>& j)
        {
            // (an import's audio pointer belongs to the worker until the job is done: do not look at it here)
            if (j->track != t.id || j->cancel.load()) return false;
            if (j->kind == JobInfo::Kind::Import) return true;
            return (j->kind == JobInfo::Kind::Analysis || j->kind == JobInfo::Kind::Reanalysis) && j->audio == t.audio;
        });
        if (covered) continue;
        auto job = std::make_shared<Job>();
        job->kind = JobInfo::Kind::Analysis;
        job->track = t.id;
        job->name = juce::String::fromUTF8 (t.name.c_str());
        job->algorithm = t.algorithm;
        job->audio = t.audio;
        addJob (job);
    }
}

std::uint64_t Engine::importFile (const juce::File& file)
{
    auto job = std::make_shared<Job>();
    job->kind = JobInfo::Kind::Import;
    job->file = file;
    job->name = file.getFileNameWithoutExtension();
    return addJob (job)->id;
}

TrackId Engine::addTrack (std::shared_ptr<const AudioData> audio, const juce::String& name, double offset)
{
    TrackId id = 0;
    theSession.performOnState ("Add Track " + name, [&] (ProjectState& s)
    {
        Track t;
        t.id = id = s.doc.newId();
        t.name = name.toStdString();
        t.colour = trackColours[std::size_t (colourIndex++) % std::size (trackColours)];
        t.audio = audio;
        t.offset = offset;
        s.doc.tracks.push_back (std::move (t));
        return RenderRanges();
    });
    theSession.setActiveTrack (id);
    return id;
}

std::uint64_t Engine::reanalyse (TrackId id, Algorithm algorithm)
{
    const auto* t = document().findTrack (id);
    if (t == nullptr || t->audio == nullptr) return 0;
    analysisCancelled.erase (id);
    auto job = std::make_shared<Job>();
    job->kind = JobInfo::Kind::Reanalysis;
    job->track = id;
    job->name = juce::String::fromUTF8 (t->name.c_str());
    job->algorithm = algorithm;
    job->audio = t->audio;
    return addJob (job)->id;
}

void Engine::cancelJob (std::uint64_t jobId)
{
    for (auto& j : activeJobs)
        if (j->id == jobId) j->cancel.store (true);
}

void Engine::cancelAllJobs()
{
    for (auto& j : activeJobs) j->cancel.store (true);
}

std::vector<JobInfo> Engine::jobs() const
{
    std::vector<JobInfo> out;
    for (const auto& j : activeJobs)
    {
        JobInfo info;
        info.id = j->id;
        info.kind = j->kind;
        info.stage = JobInfo::Stage (j->stage.load());
        info.track = j->track;
        info.name = j->name;
        info.progress = j->progress.load();
        out.push_back (info);
    }
    return out;
}

bool Engine::isTrackBusy (TrackId id) const
{
    return std::any_of (activeJobs.begin(), activeJobs.end(), [id] (const std::shared_ptr<Job>& j) { return j->track == id; });
}

void Engine::workerRun()
{
    for (;;)
    {
        std::shared_ptr<Job> job;
        {
            std::unique_lock<std::mutex> lock (jobMutex);
            jobWake.wait (lock, [this] { return workerQuit || ! jobQueue.empty(); });
            if (workerQuit) return;
            job = jobQueue.front();
            jobQueue.pop_front();
        }
        const auto post = [&] (bool finished)
        {
            const std::lock_guard<std::mutex> lock (jobMutex);
            jobEvents.emplace_back (job, finished);
        };
        const auto cancelled = [&] { return job->cancel.load(); };
        const ProgressFn progress = [&] (float p)
        {
            job->progress.store (p);
            return ! cancelled();
        };
        if (cancelled())
        {
            post (true);
            continue;
        }

        if (job->kind == JobInfo::Kind::Import)
        {
            job->stage.store (int (JobInfo::Stage::Loading));
            juce::String error;
            auto audio = loadAudioFile (job->file, error, progress);
            if (audio == nullptr)
            {
                if (! cancelled()) job->error = error;
                post (true);
                continue;
            }
            job->audio = std::move (audio);
            job->progress.store (0.0f);
            post (false); // the message thread adds the track while the analysis runs
        }
        else if (job->kind == JobInfo::Kind::Transfer)
        {
            // merge the recorded pass into the track's audio: later material replaces earlier at the same place
            job->stage.store (int (JobInfo::Stage::Loading));
            const double sr = job->base != nullptr ? job->base->sampleRate : job->pass->sampleRate;
            const auto pass = resampled (job->pass, sr);
            const double newOffset = job->base != nullptr ? std::min (job->baseOffset, job->passStart) : job->passStart;
            const auto baseAt = job->base != nullptr ? (std::int64_t) std::llround ((job->baseOffset - newOffset) * sr) : 0;
            const auto passAt = (std::int64_t) std::llround ((job->passStart - newOffset) * sr);
            const auto baseFrames = job->base != nullptr ? (std::int64_t) job->base->numFrames() : 0;
            const auto passFrames = (std::int64_t) pass->numFrames();
            const auto frames = std::max (baseAt + baseFrames, passAt + passFrames);
            const auto channels = std::max<std::size_t> ({ 1, job->base != nullptr ? job->base->numChannels() : 0, pass->numChannels() });
            // Where the host's bypass ended the pass, its fade-out into the bypass over earlier material of the same
            // audio (and the silence after it) stays the earlier material (R3-03). Nothing else is trimmed: a fade
            // or a silence the user put at a pass's edge (a region fade or trim, re-transferred) is new audio.
            auto keepTo = passFrames;
            if (job->base != nullptr && job->passEndedByHostBypass)
            {
                std::vector<SourceRange> baseMaterial;
                for (const auto& m : job->baseMaterial) baseMaterial.push_back ({ m.start, m.end });
                keepTo = trimHostFadeOut (*pass, *job->base, passAt - baseAt, baseMaterial);
            }
            auto merged = std::make_shared<AudioData>();
            merged->sampleRate = sr;
            merged->channels.assign (channels, std::vector<float> (std::size_t (frames), 0.0f));
            for (std::size_t c = 0; c < channels; ++c)
            {
                if (job->base != nullptr && job->base->numChannels() > 0)
                {
                    const auto& src = job->base->channels[std::min (c, job->base->numChannels() - 1)];
                    std::copy (src.begin(), src.end(), merged->channels[c].begin() + baseAt);
                }
                if (pass->numChannels() > 0)
                {
                    const auto& src = pass->channels[std::min (c, pass->numChannels() - 1)];
                    std::copy (src.begin(), src.begin() + keepTo, merged->channels[c].begin() + passAt);
                }
            }
            job->audio = std::move (merged);
            job->newOffset = newOffset;
            job->sourceShift = double (baseAt) / sr;
            job->replaced = { double (passAt) / sr, double (passAt + keepTo) / sr };
            // Hosts go on rendering a track for a while after its last region (silence): that is no material.
            job->replacedAudible.clear();
            for (const auto& r : audibleRanges (*job->audio, job->replaced.start, job->replaced.end))
                job->replacedAudible.push_back ({ r.start, r.end });
        }

        job->stage.store (int (JobInfo::Stage::Analysing));
        job->progress.store (0.0f);
        if (! cancelled())
        {
            AnalysisOptions options;
            options.algorithm = job->algorithm;
            job->result = analyzeAudio (*job->audio, options, progress);
            if (job->kind == JobInfo::Kind::Import && ! cancelled() && ! job->result.cancelled)
                job->tempo = detectTempo (*job->audio);
        }
        post (true);
    }
}

void Engine::handleJobEvents()
{
    std::vector<std::pair<std::shared_ptr<Job>, bool>> events;
    {
        const std::lock_guard<std::mutex> lock (jobMutex);
        events.swap (jobEvents);
    }
    for (auto& [job, finished] : events)
    {
        if (std::find (activeJobs.begin(), activeJobs.end(), job) == activeJobs.end()) continue;
        if (finished)
        {
            finishJob (job);
            continue;
        }
        if (job->cancel.load()) continue;
        // an import has loaded its file: show the track now, the notes follow when the analysis is done
        theSession.performOnState ("Import " + job->name, [&] (ProjectState& s)
        {
            Track t;
            t.id = s.doc.newId();
            t.name = job->name.toStdString();
            t.colour = trackColours[std::size_t (colourIndex++) % std::size (trackColours)];
            t.audio = job->audio;
            job->track = t.id; // before the session calls back, so that no second analysis gets queued
            s.extras[t.id].sourceFile = job->file.getFullPathName();
            s.doc.tracks.push_back (std::move (t));
            return RenderRanges();
        });
        theSession.setActiveTrack (job->track);
    }
}

void Engine::finishJob (const std::shared_ptr<Job>& job)
{
    const bool cancelled = job->cancel.load() || job->result.cancelled;
    auto& j = *job;
    if (j.kind == JobInfo::Kind::Import && j.error.isNotEmpty())
    {
        importError = j.error;
        ++importErrors;
    }
    else if (j.kind == JobInfo::Kind::Import && ! cancelled) importError.clear();

    if (cancelled || j.error.isNotEmpty())
    {
        const TrackId id = j.track;
        const auto* t = document().findTrack (id);
        if (t != nullptr && t->audio == j.audio && t->pitch == nullptr)
        {
            if (j.kind == JobInfo::Kind::Import)
            {
                // a cancelled import leaves nothing behind, also not in the undo history
                const auto audio = j.audio;
                theSession.amend ([&] (ProjectState& s)
                {
                    auto& tracks = s.doc.tracks;
                    tracks.erase (std::remove_if (tracks.begin(), tracks.end(), [&] (const Track& x) { return x.id == id && x.audio == audio; }),
                                  tracks.end());
                    return RenderRanges();
                }, true, true);
            }
            else if (j.kind == JobInfo::Kind::Analysis)
                analysisCancelled.insert (id);
        }
    }
    else if (j.kind == JobInfo::Kind::Import || j.kind == JobInfo::Kind::Analysis) finishAnalysis (j);
    else if (j.kind == JobInfo::Kind::Reanalysis) finishReanalysis (j);
    else finishTransfer (job);
    removeJob (job);
}

void Engine::finishAnalysis (Job& j)
{
    const TrackId id = j.track;
    const auto* t = document().findTrack (id);
    if (t == nullptr || t->audio != j.audio || t->pitch != nullptr) return; // the track moved on meanwhile
    if (j.result.pitch == nullptr)
    {
        analysisCancelled.insert (id);
        return;
    }
    const bool firstAnalysedTrack = std::none_of (document().tracks.begin(), document().tracks.end(),
                                                  [] (const Track& x) { return x.pitch != nullptr; });
    // ids are assigned once so that the notes are the same objects in every undo state
    auto notes = j.result.notes;
    auto nextId = document().nextId;
    for (auto& n : notes) n.id = nextId++;

    theSession.amend ([&] (ProjectState& s)
    {
        auto* track = s.doc.findTrack (id);
        if (track == nullptr || track->audio != j.audio || track->pitch != nullptr) return RenderRanges();
        track->pitch = j.result.pitch;
        track->algorithm = j.algorithm;
        track->notes = notes;
        for (auto& n : track->notes)
        {
            n.start += track->offset;
            n.end += track->offset;
            for (auto& h : n.timeHandles) h.dstTime += track->offset;
        }
        s.doc.nextId = std::max (s.doc.nextId, nextId);
        return RenderRanges().addTrack (id);
    }, true, true);

    // The first imported file sets the musical context of a standalone project. Inside a host the host's tempo rules.
    if (j.kind == JobInfo::Kind::Import && firstAnalysedTrack && ! isHosted())
    {
        const auto* track = document().findTrack (id);
        const auto key = track != nullptr ? detectKey ({ track }) : KeyEstimate();
        const auto tempo = j.tempo;
        constexpr float enough = 0.5f;
        if (key.confidence >= enough || (tempo.confidence >= enough && tempo.bpm > 0.0))
            theSession.amend ([&] (ProjectState& s)
            {
                if (key.confidence >= enough) s.doc.scale = key.scale;
                if (tempo.confidence >= enough && tempo.bpm > 0.0) s.doc.tempo.tempos = { TempoEvent { 0.0, tempo.bpm } };
                return RenderRanges();
            }, false, true);
    }
}

void Engine::finishReanalysis (Job& j)
{
    const TrackId id = j.track;
    const auto* t = document().findTrack (id);
    if (t == nullptr || t->audio != j.audio || j.result.pitch == nullptr) return;
    theSession.performOnState ("Change Algorithm", [&] (ProjectState& s)
    {
        auto* track = s.doc.findTrack (id);
        track->pitch = j.result.pitch;
        track->algorithm = j.algorithm;
        track->notes = j.result.notes;
        for (auto& n : track->notes)
        {
            n.id = s.doc.newId();
            n.start += track->offset;
            n.end += track->offset;
            for (auto& h : n.timeHandles) h.dstTime += track->offset;
        }
        return RenderRanges().addTrack (id);
    });
}

void Engine::finishTransfer (const std::shared_ptr<Job>& job)
{
    auto& j = *job;
    const TrackId id = j.track;
    const auto* t = document().findTrack (id);
    if (t == nullptr) return;
    if (t->audio != j.base || t->offset != j.baseOffset)
    {
        // The track changed while the pass was analysed (another pass arrived, undo, ...): merge again into
        // what the track is now.
        auto redo = std::make_shared<Job>();
        redo->kind = JobInfo::Kind::Transfer;
        redo->track = id;
        redo->name = j.name;
        redo->algorithm = t->algorithm;
        redo->pass = j.pass;
        redo->passStart = j.passStart;
        redo->passEndedByHostBypass = j.passEndedByHostBypass;
        redo->base = t->audio;
        redo->baseOffset = t->offset;
        if (t->audio != nullptr)
        {
            const auto* extra = theSession.trackExtra (id);
            redo->baseMaterial = extra != nullptr && ! extra->material.empty() ? extra->material
                                                                              : std::vector<TimeRange> { { 0.0, t->audio->duration() } };
        }
        addJob (redo);
        return;
    }
    if (j.result.pitch == nullptr) return;

    int replacedEdited = 0;
    const bool performed = theSession.performOnState ("Transfer", [&] (ProjectState& s)
    {
        auto* track = s.doc.findTrack (id);
        const double shift = j.sourceShift, offset = j.newOffset;
        const auto replaced = j.replaced;

        // notes of earlier material survive with their edits, unless their audio was recorded over
        std::vector<Note> kept;
        replacedEdited = 0;
        for (auto n : track->notes)
        {
            const bool edited = n.isEdited (track->offset);
            n.srcStart += shift;
            n.srcEnd += shift;
            for (auto& h : n.timeHandles) h.srcTime += shift;
            if (n.srcEnd <= replaced.start || n.srcStart >= replaced.end) kept.push_back (std::move (n));
            else if (edited) ++replacedEdited;
        }
        track->audio = j.audio;
        track->pitch = j.result.pitch;
        track->offset = offset;

        // The whole merged audio was analysed again (simple, and the analysis of unchanged audio comes out the
        // same); only the notes of the newly recorded stretch are taken from it.
        std::vector<Note> fresh;
        for (auto n : j.result.notes)
        {
            if (n.srcEnd <= replaced.start || n.srcStart >= replaced.end) continue;
            double lo = n.srcStart, hi = n.srcEnd;
            const auto keepClearOf = [&] (double a, double b)
            {
                if (b <= lo || a >= hi) return;
                if ((a + b) * 0.5 < (lo + hi) * 0.5) lo = std::max (lo, b);
                else hi = std::min (hi, a);
            };
            for (const auto& k : kept)
            {
                keepClearOf (k.srcStart, k.srcEnd);            // no source audio in two notes
                keepClearOf (k.start - offset, k.end - offset); // no overlap on the timeline
            }
            if (hi - lo < 0.02) continue;
            if (lo != n.srcStart || hi != n.srcEnd)
            {
                n.srcStart = lo;
                n.srcEnd = hi;
                n.timeHandles.clear();
                measureNote (*j.audio, *j.result.pitch, n);
            }
            n.id = s.doc.newId();
            n.start = n.srcStart + offset;
            n.end = n.srcEnd + offset;
            for (auto& h : n.timeHandles) h.dstTime += offset;
            fresh.push_back (std::move (n));
        }
        kept.insert (kept.end(), fresh.begin(), fresh.end());
        std::sort (kept.begin(), kept.end(), [] (const Note& a, const Note& b) { return a.start < b.start; });
        track->notes = std::move (kept);

        // The pass replaces the material it was recorded over; only its audible part is material (R1-11).
        auto material = j.baseMaterial;
        for (auto& m : material) { m.start += shift; m.end += shift; }
        material = withoutRange (material, replaced);
        material.insert (material.end(), j.replacedAudible.begin(), j.replacedAudible.end());
        material = mergedRanges (std::move (material));
        if (material.empty()) material.push_back (replaced); // (empty would mean "all of the audio")
        s.extras[id].material = std::move (material);
        return RenderRanges().addTrack (id);
    });
    if (performed)
    {
        ++transferNotice.serial;
        transferNotice.replacedEditedNotes = replacedEdited;
    }
}

// ---- transfer recording (message thread side) ----------------------------------------------------

void Engine::collectRecordedPasses()
{
    recorder.service();
    TransferRecorder::Event e;
    while (recorder.pop (e))
    {
        if (e.passId <= discardPassesUpTo)
        {
            recorder.recycle (e.chunk); // recorded before a project was loaded: it belongs to the old project
            continue;
        }
        if (e.chunk != nullptr && e.numFrames > 0)
        {
            if (assembly != nullptr
                && (assembly->sampleRate != e.sampleRate || assembly->channels != e.numChannels
                    || e.startSample != assembly->start + (std::int64_t) assembly->data.front().size()))
            {
                submitPass (*assembly); // not contiguous: it is a pass of its own
                assembly.reset();
            }
            if (assembly == nullptr)
            {
                assembly = std::make_unique<PassAssembly>();
                assembly->start = e.startSample;
                assembly->sampleRate = e.sampleRate;
                assembly->channels = e.numChannels;
                assembly->data.resize (std::size_t (e.numChannels));
            }
            for (int c = 0; c < e.numChannels; ++c)
            {
                const auto& src = e.chunk->channels[std::size_t (c)];
                assembly->data[std::size_t (c)].insert (assembly->data[std::size_t (c)].end(), src.begin(), src.begin() + e.numFrames);
            }
        }
        recorder.recycle (e.chunk);
        if (e.endOfPass && assembly != nullptr)
        {
            assembly->endedByHostBypass = e.endedByHostBypass;
            submitPass (*assembly);
            assembly.reset();
        }
    }
}

void Engine::submitPass (PassAssembly& pass)
{
    if (pass.data.empty() || double (pass.data.front().size()) < 0.1 * pass.sampleRate) return; // too short to be meant

    TrackId id = theSession.activeTrackId();
    if (document().findTrack (id) == nullptr)
    {
        // No track to record into: make one. It is added to every undo state so that a pending pass never loses its target.
        id = document().nextId;
        theSession.amend ([&] (ProjectState& s)
        {
            if (s.doc.findTrack (id) == nullptr)
            {
                Track t;
                t.id = id;
                t.name = "Transfer";
                t.colour = trackColours[0];
                s.doc.tracks.push_back (std::move (t));
                s.doc.nextId = std::max (s.doc.nextId, id + 1);
            }
            return RenderRanges();
        }, true, true);
        theSession.setActiveTrack (id);
    }
    const auto* t = document().findTrack (id);
    auto audio = std::make_shared<AudioData>();
    audio->sampleRate = pass.sampleRate;
    audio->channels = std::move (pass.data);

    auto job = std::make_shared<Job>();
    job->kind = JobInfo::Kind::Transfer;
    job->track = id;
    job->name = juce::String::fromUTF8 (t->name.c_str());
    job->algorithm = t->algorithm;
    job->pass = std::move (audio);
    job->passStart = double (pass.start) / pass.sampleRate;
    job->passEndedByHostBypass = pass.endedByHostBypass;
    job->base = t->audio;
    job->baseOffset = t->offset;
    if (t->audio != nullptr)
    {
        const auto* extra = theSession.trackExtra (id);
        job->baseMaterial = extra != nullptr && ! extra->material.empty() ? extra->material
                                                                         : std::vector<TimeRange> { { 0.0, t->audio->duration() } };
    }
    addJob (job);
}

void Engine::followHostTempo()
{
    if (! isHosted()) return;
    // The host's tempo and time signature are followed as ONE constant tempo for the whole timeline. Tempo
    // changes inside the host's song are not mapped yet: the TempoMap always holds a single event here.
    const double bpm = hostBpm.load();
    const int num = hostSigNum.load(), den = hostSigDen.load();
    const auto& tempo = document().tempo;
    const bool bpmDiffers = bpm > 0.0 && (tempo.tempos.size() != 1 || tempo.tempos.front().bpm != bpm);
    const bool sigDiffers = num > 0 && den > 0
                            && (tempo.signatures.size() != 1 || tempo.signatures.front().numerator != num
                                || tempo.signatures.front().denominator != den);
    if (! bpmDiffers && ! sigDiffers) return;
    const juce::ScopedValueSetter<bool> following (followingHostTempo, true);
    theSession.amend ([&] (ProjectState& s)
    {
        if (bpmDiffers) s.doc.tempo.tempos = { TempoEvent { 0.0, bpm } };
        if (sigDiffers) s.doc.tempo.signatures = { TimeSignatureEvent { 0, num, den } };
        return RenderRanges();
    }, false, false);
}

// ---- update ------------------------------------------------------------------------------------

void Engine::update()
{
    epoch.collect();
    applySampleRate();
    checkHostWatchdog();
    collectRecordedPasses();
    handleJobEvents();
    followHostTempo();
    if (isRunning()) renderer.setPriorityTime (position());

    notifyTransport();

    const int pendingNow = renderer.pendingWork();
    const auto counterNow = renderer.renderCounter();
    if (pendingNow != sentPending || counterNow != sentRenderCounter)
    {
        sentPending = pendingNow;
        sentRenderCounter = counterNow;
        theSession.notify ([] (SessionListener& l) { l.renderProgressChanged(); });
    }

    float jobProgress = -1.0f;
    if (! activeJobs.empty()) jobProgress = float (activeJobs.front()->stage.load()) + activeJobs.front()->progress.load();
    if (jobProgress != sentJobProgress)
    {
        sentJobProgress = jobProgress;
        theSession.notify ([] (SessionListener& l) { l.analysisProgressChanged(); });
    }

    if (exportDone.exchange (false))
    {
        if (exportThread.joinable()) exportThread.join();
        exportResult = exportThreadResult;
        exportRunning.store (false);
    }
    const bool exportingNow = exportRunning.load();
    const float exportNow = exportProgressValue.load();
    if (exportingNow != sentExporting || (exportingNow && exportNow != sentExportProgress))
    {
        sentExporting = exportingNow;
        sentExportProgress = exportNow;
        theSession.notify ([] (SessionListener& l) { l.exportProgressChanged(); });
    }

    // During a gesture the state is published a few times a second only (copying it at every mouse move would
    // be wasteful), but it is published: a host may save at any moment, and a drag whose mouse-up never
    // arrives must not keep its edits out of the saved state.
    const double nowMs = now();
    if (publishedStale && (! theSession.isGestureActive() || nowMs - lastGesturePublish >= 250.0))
    {
        if (theSession.isGestureActive()) lastGesturePublish = nowMs;
        publishState();
    }
    notifyHostStateChanged (nowMs); // after publishing: the host may ask for the state at once, from any thread
}

// ---- host watchdog -----------------------------------------------------------------------------------

double Engine::hostTimeoutMs() const noexcept
{
    // several blocks, and never less than half a second: hosts call irregularly (out-of-process hosting,
    // offline bounces waiting for other plugins, large buffers)
    return std::max (500.0, 8.0 * lastBlockMs.load (std::memory_order_relaxed));
}

bool Engine::isHostProcessing() const noexcept
{
    return recorderOwner.load() == 1 || now() - lastProcessMs.load() < hostTimeoutMs();
}

void Engine::checkHostWatchdog()
{
    const auto callsBefore = processCalls.load();
    if (! hosted.load() || isHostProcessing()) return;
    if (watchdogIdleHook) watchdogIdleHook();

    // The host has stopped calling process(). Hosts may do this without ever sending a block with the
    // transport stopped (Logic stops processing an effect when no region is under the playhead), so whatever
    // waits for such a block is finished here.
    const bool takeToEnd = recordingNow.load() || takeActive.load(); // armed but idle: nothing to end
    int expected = 0;
    if (takeToEnd && ! recorderOwner.compare_exchange_strong (expected, 2, std::memory_order_acquire))
        return; // process() has just been called again: it takes care of the take itself
    if (processCalls.load() != callsBefore)
    {
        // the host called again after the idle check (e.g. its first call after a gap, at the next region):
        // it is not idle, and the take goes on
        if (takeToEnd) recorderOwner.store (0, std::memory_order_release);
        return;
    }
    if (playing.exchange (false)) playRefusals.fetch_add (1);
    hostPlayingNow.store (false);
    if (! takeToEnd) return;
    endTake (true);
    recorderOwner.store (0, std::memory_order_release);
}

void Engine::endTake (bool hostMayStillPlay)
{
    // the caller owns the recorder (recorderOwner)
    recorder.endPass();
    recordingNow.store (false, std::memory_order_relaxed);
    if (! hostMayStillPlay) take.resumable = false;
    if (! take.active) return;
    take.active = false;
    takeActive.store (false, std::memory_order_relaxed);
    if (armSerial.load() != take.serial) return; // armed or disarmed again meanwhile: the user decides
    transferArmed.store (false);
    take.resumable = hostMayStillPlay;
    take.resumeSerial = take.serial;
}

void Engine::takeRecorderBlocking() noexcept
{
    for (;;)
    {
        int expected = 0;
        if (recorderOwner.compare_exchange_weak (expected, 2, std::memory_order_acquire)) return;
        std::this_thread::yield();
    }
}

void Engine::notifyTransport()
{
    const bool p = playing.load(), hp = hostPlayingNow.load(), rec = recordingNow.load(), armed = transferArmed.load(),
               h = hosted.load(), cyc = cycleOn.load(), hproc = h && isHostProcessing();
    if (p == sentPlaying && hp == sentHostPlaying && rec == sentRecording && armed == sentArmed && h == sentHosted && cyc == sentCycle
        && hproc == sentHostProcessing)
        return;
    sentPlaying = p;
    sentHostPlaying = hp;
    sentRecording = rec;
    sentArmed = armed;
    sentHosted = h;
    sentCycle = cyc;
    sentHostProcessing = hproc;
    theSession.notify ([] (SessionListener& l) { l.transportChanged(); });
}

// ---- transport and mix ---------------------------------------------------------------------------

void Engine::play()
{
    if (hosted.load() && ! isHostProcessing())
    {
        playRefusals.fetch_add (1); // nothing would advance the transport: say so instead of freezing
        return;
    }
    if (! hostPlayingNow.load()) playing.store (true);
}

void Engine::stop() { playing.store (false); }

void Engine::locate (double seconds)
{
    seconds = std::max (0.0, seconds);
    pendingLocate.store (seconds);
    if (! isRunning()) renderer.setPriorityTime (seconds);
}

double Engine::position() const noexcept
{
    const double pending = pendingLocate.load();
    return std::isnan (pending) || hostPlayingNow.load() ? positionSeconds.load() : pending;
}

void Engine::setCycleEnabled (bool on) { cycleOn.store (on); }

void Engine::setCycleRange (double start, double end)
{
    if (end < start) std::swap (start, end);
    cycleStart.store (std::max (0.0, start));
    cycleEnd.store (std::max (0.0, end));
}

void Engine::setMasterGainDb (float db) { masterDb.store (db); }

bool Engine::isProjectSourceFile (const juce::File& file) const
{
    // Only an existing file can be overwritten. Compare file identity (device + inode on POSIX, volume + file index on
    // Windows), which sees through symlinked folders, link chains, hard links and other spellings of the same path.
    if (file == juce::File() || ! file.existsAsFile()) return false;
    const auto toPath = [] (const juce::File& f)
    { return std::filesystem::path (reinterpret_cast<const char8_t*> (f.getFullPathName().toRawUTF8())); };
    const auto target = toPath (file);
    for (const auto& [id, extra] : theSession.state().extras)
    {
        if (extra.sourceFile.isEmpty() || ! juce::File::isAbsolutePath (extra.sourceFile)) continue;
        const juce::File source (extra.sourceFile);
        std::error_code ec;
        if (std::filesystem::equivalent (target, toPath (source), ec)) return true;
        if (ec && (source == file || source.getLinkedTarget() == file.getLinkedTarget())) return true; // fallback
    }
    return false;
}

bool Engine::commitPendingMasterGainDb()
{
    const float db = masterDb.load();
    return db != theSession.state().masterGainDb && commitMasterGainDb (db);
}

bool Engine::commitMasterGainDb (float db)
{
    masterDb.store (db);
    return theSession.performOnState ("Change Master Level", [db] (ProjectState& s)
    {
        s.masterGainDb = db;
        return RenderRanges();
    });
}

OutputLevels Engine::outputLevels (bool reset) noexcept
{
    OutputLevels levels;
    levels.peakLeft = reset ? peakLeft.exchange (0.0f) : peakLeft.load();
    levels.peakRight = reset ? peakRight.exchange (0.0f) : peakRight.load();
    return levels;
}

void Engine::auditionNote (TrackId trackId, NoteId noteId)
{
    if (const auto* t = document().findTrack (trackId))
        if (const auto* n = t->findNote (noteId)) auditionRange (trackId, n->start, n->end);
}

void Engine::auditionRange (TrackId trackId, double startSeconds, double endSeconds)
{
    const auto* t = document().findTrack (trackId);
    auto cache = renderer.cacheFor (trackId);
    if (t == nullptr || cache == nullptr || ! (endSeconds > startSeconds)) return;
    Track audible = *t; // the note is heard even if its track is muted or another one is soloed
    audible.mute = false;
    const auto gain = trackMixGain (audible, false);
    auto a = std::make_unique<Audition>();
    a->serial = ++auditionSerial;
    a->start = (std::int64_t) std::llround (startSeconds * cache->sampleRate());
    a->end = (std::int64_t) std::llround (endSeconds * cache->sampleRate());
    a->cache = std::move (cache);
    a->left = gain.left;
    a->right = gain.right;
    a->requestedMs = now();
    if (! isRunning()) renderer.setPriorityTime (startSeconds);
    epoch.retire (audition.exchange (a.release()));
}

void Engine::stopAudition() { epoch.retire (audition.exchange (nullptr)); }

void Engine::setHostMatchCheck (bool on)
{
    if (matchCheckOn.exchange (on) == on) return;
    mismatchPending.clear();
    if (on)
    {
        mismatchAcknowledged.clear();
        ++referenceSerial; // verdicts from before were made without the check: start afresh
        rebuildSnapshot();
        mismatchPolled = mismatchSerial.load(); // a mismatch found before (not polled yet) is not reported now
    }
}

std::optional<Engine::MismatchPlace> Engine::pendingHostMismatchPlace()
{
    const auto serial = mismatchSerial.load (std::memory_order_acquire);
    if (serial != mismatchPolled)
    {
        // the places reported since the last poll, oldest first (the log keeps the latest ones)
        auto from = mismatchPolled;
        if (serial - from > std::uint32_t (mismatchLog.size())) from = serial - std::uint32_t (mismatchLog.size());
        mismatchPolled = serial;
        for (auto k = from; k != serial; ++k)
        {
            const auto& entry = mismatchLog[std::size_t (k % mismatchLog.size())];
            const MismatchPlace place { entry.at.load (std::memory_order_relaxed), entry.heardAt.load (std::memory_order_relaxed) };
            const auto near = [&] (double x) { return std::abs (x - place.atSeconds) < mismatchNear; };
            if (! matchCheckOn.load() || std::any_of (mismatchAcknowledged.begin(), mismatchAcknowledged.end(), near)) continue;
            // the latest is shown (last): a place found again moves to the end, when full the oldest goes
            const auto same = std::find_if (mismatchPending.begin(), mismatchPending.end(), [&] (const MismatchPlace& p) { return near (p.atSeconds); });
            // (the newer report says what is true now: a place reported as heard elsewhere and then found to differ
            // in place, e.g. moved back over its old place, is shown as that, with "Play Edits Anyway")
            if (same != mismatchPending.end())
                mismatchPending.erase (same);
            else if (mismatchPending.size() >= 64)
                mismatchPending.erase (mismatchPending.begin());
            mismatchPending.push_back (place);
        }
    }
    if (! matchCheckOn.load()) mismatchPending.clear();
    if (mismatchPending.empty()) return std::nullopt;
    auto latest = mismatchPending.back();
    latest.places = int (mismatchPending.size());
    latest.firstAtSeconds = std::min_element (mismatchPending.begin(), mismatchPending.end(), [] (const MismatchPlace& a, const MismatchPlace& b)
    {
        return a.atSeconds < b.atSeconds;
    })->atSeconds;
    return latest;
}

std::optional<double> Engine::pendingHostMismatch()
{
    const auto place = pendingHostMismatchPlace();
    if (! place.has_value()) return std::nullopt;
    return place->atSeconds;
}

void Engine::acknowledgeHostMismatch()
{
    pendingHostMismatch(); // (takes in a mismatch that is not polled yet)
    for (const auto& p : mismatchPending) mismatchAcknowledged.push_back (p.atSeconds);
    mismatchPending.clear();
    if (mismatchAcknowledged.size() > 1024)
        mismatchAcknowledged.erase (mismatchAcknowledged.begin(), mismatchAcknowledged.end() - 1024);
}

void Engine::setTransferArmed (bool armed)
{
    armSerial.fetch_add (1); // a take that is still going on no longer disarms (or re-arms) by itself
    transferArmed.store (armed);
}

// ---- audio thread ------------------------------------------------------------------------------

void Engine::prepare (double newRate, int maxBlockSize)
{
    if (! (newRate > 0.0)) return;
    const double position = positionSeconds.load();
    scratchSize = std::max (64, maxBlockSize);
    // a cover ramp, the inset at a material edge and a quiet run
    aheadSize = std::max (1, int (std::lround (0.005 * newRate))) + int (std::lround (0.008 * newRate)) + handoverRun;
    scratch.calloc (std::size_t (scratchSize) * 8 + std::size_t (aheadSize) * 4);
    matchStates = {};
    matchStream = {};
    handover = {};
    renderCut = false;
    slowStartLeft = 0;
    probe = {};
    matchCellSamples = std::max<std::int64_t> (1, std::llround (matchCellSeconds * newRate));
    matchWindow = std::max (256, int (std::lround (matchWindowSeconds * newRate)));
    matchLowpass = 1.0 - std::exp (-2.0 * 3.141592653589793 * matchLowpassHz / newRate);
    matchLag = std::clamp (int (std::lround (returnLagRange * newRate)), 2, MatchStream::maxLag);
    matchLagTolerance = std::max (1.0, returnLagDrift * newRate);
    playPos = (std::int64_t) std::llround (position * newRate);
    wasActive = false;
    coverState = 0.0f;
    lastCoverTarget = 0.0f;
    masterCurrent = -1.0f;
    lastHostIdlePos = std::numeric_limits<std::int64_t>::min();
    if (audioRate.exchange (newRate) != newRate || snapshot.load() == nullptr || renderer.sampleRate() != newRate)
    {
        rateDirty.store (true);
        if (isMessageThreadOrNone()) applySampleRate(); // otherwise update() does it on the message thread
    }
}

void Engine::release()
{
    takeRecorderBlocking(); // processing is stopped while this is called; only the watchdog may hold it briefly
    // Hosts also release and prepare again during playback (VST3 deactivate/activate, AU Cleanup/Initialize
    // on a block size change): if the next block is where that playback has got to, the take goes on.
    endTake (true);
    recorderOwner.store (0, std::memory_order_release);
}

void Engine::process (juce::AudioBuffer<float>& buffer, const HostTransport* host, bool nonRealtime)
{
    // The recorder and the take belong to this call, unless another thread is just ending a take (then this
    // block is not recorded; it never waits).
    processCalls.fetch_add (1);
    int expectedOwner = 0;
    const bool ownsRecorder = recorderOwner.compare_exchange_strong (expectedOwner, 1, std::memory_order_acquire);
    struct Done
    {
        Engine& e;
        bool owns;
        ~Done()
        {
            e.lastProcessMs.store (e.now());
            if (owns) e.recorderOwner.store (0, std::memory_order_release);
        }
    } done { *this, ownsRecorder };
    const double nowMs = now();

    const int numChannels = buffer.getNumChannels(), total = buffer.getNumSamples();
    const bool hostPlaying = host != nullptr && host->playing;
    if (host != nullptr) hosted.store (true, std::memory_order_relaxed); // a block without a playhead does not un-host
    hostPlayingNow.store (hostPlaying, std::memory_order_relaxed);
    if (host != nullptr)
    {
        if (host->bpm > 0.0) hostBpm.store (host->bpm, std::memory_order_relaxed);
        if (host->sigNumerator > 0 && host->sigDenominator > 0)
        {
            hostSigNum.store (host->sigNumerator, std::memory_order_relaxed);
            hostSigDen.store (host->sigDenominator, std::memory_order_relaxed);
        }
    }
    if (numChannels == 0 || total == 0) return;
    if (scratchSize == 0) // prepare() was never called
    {
        if (host == nullptr) buffer.clear();
        return;
    }
    const double sr = audioRate.load (std::memory_order_relaxed);
    const double previousBlockMs = lastBlockMs.exchange (1000.0 * double (total) / sr, std::memory_order_relaxed);
    const std::int64_t hostPos = host == nullptr ? 0
                                 : host->hasTimeSamples ? host->timeSamples : (std::int64_t) std::llround (host->timeSeconds * sr);

    // After a bypass, or when the host has not called for a while (Logic stops processing a track with no
    // region under the playhead, and while its own bypass is on), what played before is over: unless playback
    // simply goes on where it was, the next block must neither fade out the audio of that old place nor
    // crossfade from it.
    if (nowMs - lastProcessMs.load() > std::max (100.0, 4.0 * previousBlockMs) && ! (hostPlaying && hostPos == playPos))
        dropPlaybackState();

    if (nonRealtime && (hostPlaying || playing.load()))
    {
        // offline bounce: quality before speed, wait until the range about to play is rendered (and what
        // handOverInSilence reads ahead of it: otherwise its decisions could differ between bounces)
        const double start = hostPlaying ? double (hostPos) / sr : positionSeconds.load();
        for (int i = 0; i < 10000 && ! renderer.isRangeClean (start, start + double (total + aheadSize) / sr); ++i)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }

    float* out0 = buffer.getWritePointer (0);
    float* out1 = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;
    for (int c = 2; c < numChannels; ++c) buffer.clear (c, 0, total);

    const AudioEpoch::ScopedAudioBlock audioBlock (epoch);
    const MixSnapshot* snap = snapshot.load (std::memory_order_seq_cst);
    if (snap != nullptr && snap->sampleRate != sr) snap = nullptr; // sample rate changed, new caches not there yet

    for (int offset = 0; offset < total;)
    {
        const int n = std::min (total - offset, scratchSize);
        processChunk (out0 + offset, out1 != nullptr ? out1 + offset : nullptr, n, host, hostPos + (hostPlaying ? offset : 0), snap,
                      ownsRecorder, nowMs, nonRealtime);
        offset += n;
    }
}

void Engine::dropPlaybackState() noexcept
{
    wasActive = false;
    coverState = 0.0f;
    lastCoverTarget = 0.0f;
}

void Engine::processBypassed() noexcept
{
    playing.store (false); // the own transport cannot play while the host bypasses the plugin
    dropPlaybackState();
    // A take goes on after the bypass (the next pass starts where the host is then), but this pass ends here: its
    // last samples may be the host's fade-out into the bypass (R3-03).
    int expectedOwner = 0;
    if (recorderOwner.compare_exchange_strong (expectedOwner, 1, std::memory_order_acquire))
    {
        if (recorder.isRecording())
        {
            recorder.endPass (true);
            recordingNow.store (false, std::memory_order_relaxed);
        }
        recorderOwner.store (0, std::memory_order_release);
    }
    const AudioEpoch::ScopedAudioBlock audioBlock (epoch);
    if (const Audition* a = audition.load (std::memory_order_seq_cst))
    {
        auditionPlaying = a->serial; // over (or never started)
        auditionPos = a->end;
    }
}

void Engine::mixSegment (const MixSnapshot& snap, std::int64_t pos, int n, int offsetInChunk, int chunkLength) noexcept
{
    float* left = scratch.get() + offsetInChunk;
    float* right = scratch.get() + scratchSize + offsetInChunk;
    for (const auto& t : snap.tracks)
    {
        auto& state = *t.state;
        if (! state.primed)
        {
            state.left = t.left;
            state.right = t.right;
            state.primed = true;
        }
        // gains glide to their new values over the chunk
        const float stepL = (t.left - state.left) / float (chunkLength), stepR = (t.right - state.right) / float (chunkLength);
        const float gainL = state.left + stepL * float (offsetInChunk), gainR = state.right + stepR * float (offsetInChunk);
        if (gainL == 0.0f && gainR == 0.0f && stepL == 0.0f && stepR == 0.0f) continue;
        t.cache->addTo (pos, n, left, right, gainL, stepL, gainR, stepR);
    }
}

Engine::MatchState& Engine::matchStateFor (std::int64_t cell, std::uint64_t serial, std::int64_t pos) noexcept
{
    ++matchUse;
    // Playing on into a cell: the latest evidence counts (a verdict kept from an earlier playback may be out of
    // date, e.g. the region was moved since). A playback that starts in the cell starts with its verdict.
    const bool continuous = matchStream.nextPos == pos && matchStream.serial == serial;
    MatchState* oldest = &matchStates[0];
    for (auto& m : matchStates)
    {
        if (m.cell == cell)
        {
            if (m.serial != serial) m = MatchState { cell, serial }; // other audio to compare with: judge afresh
            if (continuous) m.mismatch = matchStream.mismatch;
            m.lastUse = matchUse;
            return m;
        }
        if (m.lastUse < oldest->lastUse) oldest = &m;
    }
    *oldest = MatchState { cell, serial, matchUse, continuous && matchStream.mismatch };
    return *oldest;
}

void Engine::reportMismatch (double atSeconds, double heardAtSeconds) noexcept
{
    // every place, also when several are found between two polls (an offline bounce runs fast)
    const auto slot = std::size_t (mismatchSerial.load (std::memory_order_relaxed) % mismatchLog.size());
    mismatchLog[slot].at.store (atSeconds, std::memory_order_relaxed);
    mismatchLog[slot].heardAt.store (heardAtSeconds, std::memory_order_relaxed);
    mismatchAt.store (atSeconds, std::memory_order_relaxed);
    mismatchHeardAt.store (heardAtSeconds, std::memory_order_relaxed);
    mismatchSerial.fetch_add (1, std::memory_order_release);
}

bool Engine::checkHostMatch (MatchState& m, const float* in0, const float* in1, const float* reference, const float* known, int n,
                             std::int64_t pos, bool nonRealtime) noexcept
{
    auto& s = matchStream;
    if (s.nextPos != pos || s.serial != m.serial)
    {
        // An offline render that goes on without a jump stays cut past the end of a coverage range: its silent
        // tail may run on into the next transferred region's place (R2-04).
        const bool keepCut = nonRealtime && renderCut && s.serial == m.serial;
        s = MatchStream {};
        s.serial = m.serial;
        s.cut = renderCut = keepCut;
    }
    s.nextPos = pos + n;
    const double sr = audioRate.load (std::memory_order_relaxed);
    const int window = matchWindow;
    const double c = matchLowpass;
    const int lag = matchLag, lags = 2 * matchLag + 1;
    for (int i = 0; i < n;)
    {
        const int count = std::min (n - i, window - s.count);
        double sxx = 0.0, syy = 0.0, sxy = 0.0, recorded = 0.0;
        double x1 = s.x1, x2 = s.x2, y1 = s.y1, y2 = s.y2;
        int at = s.recentAt;
        for (int k = i; k < i + count; ++k)
        {
            recorded += known[k];
            const double x = in1 != nullptr ? 0.5 * (double (in0[k]) + double (in1[k])) : double (in0[k]);
            x1 += c * (x - x1);
            x2 += c * (x1 - x2);
            y1 += c * (double (reference[k]) - y1);
            y2 += c * (y1 - y2);
            sxx += x2 * x2;
            syy += y2 * y2;
            sxy += x2 * y2;
            // the input lag samples ago against the reference lag - j samples later than it (j = 0..2 lag)
            at = at == 0 ? lags - 1 : at - 1;
            s.yRecent[std::size_t (at)] = s.yRecent[std::size_t (at + lags)] = y2;
            s.xRecent[std::size_t (at)] = x2;
            const double late = s.xRecent[std::size_t ((at + lag) % lags)];
            const double* y = s.yRecent.data() + at; // y[j]: the reference j samples ago
            for (int j = 0; j < lags; ++j) s.sxyLag[std::size_t (j)] += late * y[j];
        }
        s.recentAt = at;
        s.x1 = x1, s.x2 = x2, s.y1 = y1, s.y2 = y2;
        s.sxx += sxx;
        s.syy += syy;
        s.sxy += sxy;
        s.recorded += recorded;
        s.count += count;
        i += count;
        if (s.count < window) break;

        // judge the window
        const double ex = s.sxx / s.count, ey = s.syy / s.count;
        int evidence = 0; // 1 same audio, -1 different, 0 too quiet to tell
        bool decisive = false;
        double peakLag = 0.0; // where evidence is 1: the input's lag (samples) at the peak of the cross-correlation ...
        bool peakInside = false; // ... if that lies inside -matchLag..matchLag
        if (std::max (ex, ey) > matchLoud)
        {
            if (ex < matchSilent)
                evidence = -1, decisive = true; // the transferred sound is gone (region moved away, muted, cut)
            else if (ey < matchSilent)
                // Silence was recorded here and the host plays sound: other audio. Where nothing was recorded (a gap
                // between passes, a note moved past the take) the host's audio is unknown: no evidence.
                evidence = s.recorded >= 0.5 * s.count ? -1 : 0;
            else if (std::min (ex, ey) > matchLoud)
            {
                // Only where both are loud: quiet room tone next to a little noise or reverb on one side says nothing.
                // Signed: a moved sustained vowel correlates with the original by about cos(phase), so |rho| would
                // call stretches of a moved region the same audio. A polarity flip therefore counts as other audio.
                const double rho = s.sxy / std::sqrt (s.sxx * s.syy);
                evidence = rho > matchRho ? 1 : (rho < mismatchRho ? -1 : 0);
                if (evidence > 0)
                {
                    const auto& v = s.sxyLag;
                    int j = 0;
                    for (int q = 1; q < lags; ++q)
                        if (v[std::size_t (q)] > v[std::size_t (j)]) j = q;
                    if (j > 0 && j < lags - 1)
                    {
                        // (parabolic interpolation between the lags)
                        const double a = v[std::size_t (j - 1)], b = v[std::size_t (j)], d = v[std::size_t (j + 1)];
                        const double curve = a - 2.0 * b + d;
                        peakLag = double (j - lag) + (curve < 0.0 ? std::clamp (0.5 * (a - d) / curve, -0.5, 0.5) : 0.0);
                        peakInside = true;
                    }
                }
            }
            else if (ex < ey * mutedRatio)
                evidence = -1; // loud transferred audio, next to nothing in the host (moved away, noise before the plugin)
            else if (ex > loudInput && ey < ex * loudOverQuiet && s.recorded >= 0.5 * s.count)
                evidence = -1; // clear sound in the host where the transfer recorded only room tone (R3-06)
        }
        if (decisive && nonRealtime && (s.cut || (s.sameSeen && s.differentSinceSame <= 1)))
        {
            // An offline render went on from the transferred audio into digital silence: the end of a bounce's
            // range, whose tail the host renders with the region cut there (R2-04). (The window where it is cut,
            // and the low-pass's decay after it, may say "different" once.) The input passes through for the rest
            // of this render, but that is not news (nothing moved), and no verdict is kept for the place.
            s.cut = renderCut = true;
            s.mismatchRun = s.lagRun = 0;
        }
        else if (evidence < 0)
        {
            s.lagRun = 0;
            ++s.differentSinceSame;
            if (++s.mismatchRun >= (decisive ? 1 : mismatchWindows) && ! m.mismatch)
            {
                m.mismatch = true;
                reportMismatch (double (pos + i) / sr - double (window) / sr, -1.0);
            }
        }
        else if (evidence > 0)
        {
            s.mismatchRun = 0;
            s.sameSeen = true;
            s.differentSinceSame = 0;
            s.cut = renderCut = false;
            if (m.mismatch)
            {
                // where the input passes through: back to the edits once the peak lag has stayed put (see returnWindows)
                if (! peakInside)
                    s.lagRun = 0;
                else if (s.lagRun == 0 || std::max (s.runLagHigh, peakLag) - std::min (s.runLagLow, peakLag) > matchLagTolerance)
                {
                    s.lagRun = 1;
                    s.runLagLow = s.runLagHigh = peakLag;
                }
                else
                {
                    ++s.lagRun;
                    s.runLagLow = std::min (s.runLagLow, peakLag);
                    s.runLagHigh = std::max (s.runLagHigh, peakLag);
                }
                if (s.lagRun >= returnWindows) m.mismatch = false;
            }
            else
                s.lagRun = 0;
        }
        s.sxyLag.fill (0.0);
        s.sxx = s.syy = s.sxy = s.recorded = 0.0;
        s.count = 0;
        // decayed low-pass states are flushed to zero (no denormals where the caller does not flush them)
        for (auto* v : { &s.x1, &s.x2, &s.y1, &s.y2 })
            if (std::abs (*v) < denormalFloor) *v = 0.0;
    }
    s.mismatch = m.mismatch;
    return m.mismatch || s.cut;
}

void Engine::handOverInSilence (const MixSnapshot& snap, const float* in0, const float* in1, const float* mixLeft, const float* mixRight,
                                const float* reference, float* cover, float* ceiling, int n, std::int64_t pos) noexcept
{
    // Under a checked coverage range, where the edits play nothing and the transfer recorded digital silence
    // (the padding at a region's edges, a gap between regions) but the host plays sound (the region was moved
    // there and is played anyway, a region placed next to it), the host's sound is heard instead of the silence
    // (R2-02). Each condition must hold for a little while (a zero crossing is no silence, a sample of sound no
    // sound); cover then follows over its usual 5 ms ramp. Where the host plays the same digital silence, nothing
    // changes.
    // Where the edits stop while the host's sound clearly goes on (the transferred material ends in the middle of
    // the host's audio: a moved region played anyway, a region lengthened after the transfer), waiting for the
    // quiet and then fading the host's sound in would leave a dip of a few ms (R4-02). The edits ahead are known
    // (rendered): the crossfade then ends before the edits stop (ceiling[] caps cover over the 5 ms before). As at
    // any edge of the material it ends 8 ms before it, where the renderer starts to fade the note out (a crossfade
    // into that fade would still dip). Where the edits stop within that long after this block, it begins in this
    // block (the edits are read that far ahead, and the host's sound at the end of this block is taken to go on)
    // and goes on in the next ones.
    auto& h = handover;
    constexpr int run = handoverRun;
    if (h.nextPos != pos) h = Handover {};
    h.nextPos = pos + n;
    const double sr = audioRate.load (std::memory_order_relaxed);
    const int ramp = std::max (1, int (std::lround (0.005 * sr)));        // (as the cover ramp)
    const int inset = std::max (0, std::min (int (std::lround (0.008 * sr)), aheadSize - run - ramp)); // (as materialInset)

    // the crossfade before the edits stop at quietAt (as far before as this block allows)
    const auto applyRamp = [&]
    {
        const auto a = std::max (pos, h.rampEnd - h.rampLength), b = std::min (pos + n, h.quietAt);
        for (auto p = a; p < b; ++p)
            ceiling[p - pos] = std::min (ceiling[p - pos], std::max (0.0f, float (h.rampEnd - p) / float (h.rampLength)));
    };
    const auto rampTo = [&] (std::int64_t quietAt)
    {
        h.quietAt = quietAt;
        h.rampEnd = quietAt - inset;
        h.rampLength = ramp;
        if (h.rampEnd - h.rampLength < pos)
        {
            // The samples before were played without it: from here on, at the usual slope. Where that no longer
            // fits before the edits stop, it simply goes on past quietAt (cover is 0 there, handing, and falls at
            // the same slope: no kink, no step where the edits stop just inside a block).
            h.rampEnd = pos + ramp;
            h.rampLength = ramp;
        }
        if (h.rampLength > 0) applyRamp();
    };
    // a crossfade that began in an earlier block goes on here
    if (h.rampLength > 0) applyRamp();

    // the edits and the transferred audio just after these samples, read when needed (into scratch: no
    // allocation on the audio thread)
    float* aheadLeft = scratch.get() + std::size_t (scratchSize) * 8;
    float* aheadRight = aheadLeft + aheadSize;
    float* aheadReference = aheadRight + aheadSize;
    float* history = aheadReference + aheadSize; // |transferred audio| before pos: a ring of aheadSize samples
    int aheadRead = 0;
    const auto readAhead = [&] (int count)
    {
        count = std::min (count, aheadSize);
        if (count <= aheadRead) return;
        std::fill_n (aheadLeft, count, 0.0f);
        std::fill_n (aheadRight, count, 0.0f);
        std::fill_n (aheadReference, count, 0.0f);
        for (const auto& t : snap.tracks)
            if (t.left != 0.0f || t.right != 0.0f) t.cache->addTo (pos + n, count, aheadLeft, aheadRight, t.left, 0.0f, t.right, 0.0f);
        for (const auto& r : snap.references)
        {
            const auto frames = (std::int64_t) r.audio->numFrames();
            const auto a = std::max (pos + n, r.offset), b = std::min (pos + n + count, r.offset + frames);
            const float scale = 1.0f / float (r.audio->channels.size());
            for (const auto& ch : r.audio->channels)
                for (auto p = a; p < b; ++p) aheadReference[p - pos - n] += ch[std::size_t (p - r.offset)] * scale;
        }
        aheadRead = count;
    };
    const auto quietAt = [&] (int i)
    {
        if (i < n)
            return std::abs (reference[i]) <= handoverQuiet && std::abs (mixLeft[i]) <= handoverQuiet && std::abs (mixRight[i]) <= handoverQuiet;
        readAhead (run);
        const auto k = std::size_t (i - n);
        return std::abs (aheadReference[k]) <= handoverQuiet && std::abs (aheadLeft[k]) <= handoverQuiet && std::abs (aheadRight[k]) <= handoverQuiet;
    };
    const auto loud = [&] (int i) { return std::abs (in0[i]) > handoverLoud || (in1 != nullptr && std::abs (in1[i]) > handoverLoud); };
    const auto checkedAt = [&] (std::int64_t p)
    {
        const auto r = std::partition_point (snap.coverage.begin(), snap.coverage.end(),
                                             [p] (const std::pair<std::int64_t, std::int64_t>& c) { return c.second <= p; });
        return r != snap.coverage.end() && r->first <= p && snap.coverageChecked[std::size_t (r - snap.coverage.begin())] != 0;
    };

    auto it = std::partition_point (snap.coverage.begin(), snap.coverage.end(),
                                    [pos] (const std::pair<std::int64_t, std::int64_t>& r) { return r.second <= pos; });
    bool wasQuiet = h.quietRun > 0;
    for (int i = 0; i < n; ++i)
    {
        const bool quiet = quietAt (i);
        const bool sound = std::abs (in0[i]) > handoverQuiet || (in1 != nullptr && std::abs (in1[i]) > handoverQuiet);
        const bool starts = quiet && ! wasQuiet;
        wasQuiet = quiet;
        h.quietRun = quiet ? std::min (h.quietRun + 1, run) : 0;
        h.sinceSound = sound ? 0 : std::min (h.sinceSound + 1, run);
        if (! quiet || h.sinceSound >= run) h.handing = false;
        const auto p = pos + i;
        while (it != snap.coverage.end() && it->second <= p) ++it;
        const bool checked = it != snap.coverage.end() && it->first <= p && snap.coverageChecked[std::size_t (it - snap.coverage.begin())] != 0;
        if (starts && p == h.quietAt)
            h.handing = true; // the crossfade found ahead ends here
        else if (starts && checked && ! h.handing)
        {
            // the edits stop here for a while: does the host's sound go on clearly (past a few samples of
            // latency between the host's audio and the transferred audio)?
            bool stays = true;
            for (int k = i + 1; k < i + run && stays; ++k) stays = quietAt (k);
            bool goesOn = false;
            const int from = std::min (i + 8, n - 1), to = std::min (i + run, n);
            for (int k = from; k < to && ! goesOn; ++k) goesOn = loud (k);
            if (stays && goesOn)
            {
                rampTo (p); // (shorter where that lies before this block and was not seen ahead of it)
                h.handing = true;
            }
        }
        if (h.quietRun >= run && h.sinceSound < run) h.handing = true;
        if (h.handing && checked) cover[i] = 0.0f;
    }

    // Do the edits stop soon after this block, under the host's sound? Then the crossfade begins here. The host's
    // sound ahead is not known yet: it is taken to go on where the transferred audio was cut (still loud just
    // before its digital silence: the transfer or the region ended in the middle of a sound). Where that faded out,
    // the host's audio is likely the same (played in place) and ends there too; where it goes on anyway, the
    // hand-over is found above once it is heard. (Read only where it can be: the samples ahead not yet known to be
    // all sound, with the same snapshot.)
    const auto end = pos + n;
    const int within = ramp + inset;
    const auto lookAhead = [&]
    {
        if (wasQuiet || h.handing || h.quietAt >= end || n < 8) return;
        if (h.noStartSnapshot == &snap && end + within <= h.noStartBefore) return;
        bool hostGoesOn = false;
        for (int k = n - 8; k < n && ! hostGoesOn; ++k) hostGoesOn = loud (k);
        if (! hostGoesOn) return;
        readAhead (within + run);
        const auto quietAhead = [&] (int k)
        {
            return std::abs (aheadReference[k]) <= handoverQuiet && std::abs (aheadLeft[k]) <= handoverQuiet && std::abs (aheadRight[k]) <= handoverQuiet;
        };
        // |transferred audio| at timeline sample p (0 where not known)
        const auto referenceAt = [&] (std::int64_t p) -> float
        {
            if (p >= end) return std::abs (aheadReference[p - end]);
            if (p >= pos) return std::abs (reference[p - pos]);
            const auto back = int (pos - p); // 1: the sample just before this block
            return back > h.historyCount ? 0.0f : history[(h.historyAt - back + aheadSize) % aheadSize];
        };
        // cut before q: where it last sounds (within a ramp before q), as loud over its last samples as over the
        // ramp before (a fade-out is quieter by then)
        const auto cutAt = [&] (std::int64_t q)
        {
            auto e = q;
            while (e > q - ramp && referenceAt (e - 1) <= handoverQuiet) --e;
            if (e == q - ramp) return false;
            float last = 0.0f, earlier = 0.0f;
            for (auto p = e - ramp; p < e; ++p)
            {
                auto& peak = p >= e - cutWindow ? last : earlier;
                peak = std::max (peak, referenceAt (p));
            }
            return last > handoverLoud && last >= 0.5f * earlier;
        };
        // Do the edits carry the sound that ends at q? Over the ramp's window, before the renderer's fade-out, they
        // must be at least half as loud as the transferred audio. Where the user muted, deleted or turned down the
        // last note, the host's (dry) sound there is what was taken away: no crossfade to it.
        const auto editsCarry = [&] (std::int64_t q)
        {
            const auto a = std::max (pos, q - within), b = q - inset;
            if (b <= a) return false; // (nothing known before it: the hand-over is found in the block instead)
            float maxEdits = 0.0f, maxReference = 0.0f;
            for (auto p = a; p < b; ++p)
            {
                const bool ahead = p >= end;
                const auto k = std::size_t (ahead ? p - end : p - pos);
                const float l = ahead ? aheadLeft[k] : mixLeft[k], r = ahead ? aheadRight[k] : mixRight[k];
                maxEdits = std::max ({ maxEdits, std::abs (l), std::abs (r) });
                maxReference = std::max (maxReference, std::abs (ahead ? aheadReference[k] : reference[k]));
            }
            return maxEdits >= 0.5f * maxReference;
        };
        bool anyQuiet = false;
        bool before = false; // (quiet at the end of this block: no)
        for (int j = 0; j < within; ++j)
        {
            const bool q = quietAhead (j);
            anyQuiet = anyQuiet || q;
            const bool starts = q && ! before;
            before = q;
            if (! starts) continue;
            bool stays = true;
            for (int k = j + 1; k < j + run && stays; ++k) stays = quietAhead (k);
            if (stays && checkedAt (end + j))
            {
                if (cutAt (end + j) && editsCarry (end + j)) rampTo (end + j);
                return;
            }
        }
        for (int j = within; j < within + run && ! anyQuiet; ++j) anyQuiet = quietAhead (j);
        if (! anyQuiet)
        {
            h.noStartSnapshot = &snap;
            h.noStartBefore = end + within + run;
        }
    };
    lookAhead();

    // this block's transferred audio goes into the history
    for (int i = 0; i < n; ++i)
    {
        history[h.historyAt] = std::abs (reference[i]);
        h.historyAt = (h.historyAt + 1) % aheadSize;
    }
    h.historyCount = std::min (h.historyCount + n, aheadSize);
}

void Engine::probeMovedAudio (const MixSnapshot& snap, const float* in0, const float* in1, int n, std::int64_t pos) noexcept
{
    // A host that calls the plugin only near regions (Logic) never lets it hear the old place of a region moved
    // far away (R2-01). The moved region is recognised where it is heard instead: where the host's input starts
    // after digital silence outside the coverage, it is compared (as in checkHostMatch) with the transferred
    // audio after each place where that started after digital silence. The same audio there: the region was
    // moved (or copied) there, and its edits stay where it was transferred.
    auto& pr = probe;
    if (pr.nextPos != pos || pr.serial != snap.referenceSerial)
    {
        pr.active = false;
        pr.zeros = 0;
        pr.serial = snap.referenceSerial;
        pr.found = false;
    }
    pr.nextPos = pos + n;
    const double sr = audioRate.load (std::memory_order_relaxed);
    const int silence = std::max (1, int (std::lround (probeSilenceSeconds * sr)));
    const double c = matchLowpass;
    for (int i = 0; i < n; ++i)
    {
        const auto p = pos + i;
        const float a = in0[i], b = in1 != nullptr ? in1[i] : a;
        const bool sound = a != 0.0f || b != 0.0f;
        if (! pr.active && sound && pr.zeros >= silence)
        {
            // a start outside the coverage (inside, checkHostMatch judges)
            const auto it = std::partition_point (snap.coverage.begin(), snap.coverage.end(),
                                                  [p] (const std::pair<std::int64_t, std::int64_t>& r) { return r.second <= p; });
            // A start at a transferred start is that region in place (one that begins with more than 50 ms below
            // -80 dBFS starts outside its coverage): copies of its audio elsewhere in the transfer say nothing.
            const bool inPlace = std::any_of (snap.onsets.begin(), snap.onsets.end(),
                                              [&] (const MixSnapshot::Onset& o) { return std::abs (o.at - p) < silence; });
            if (! inPlace && (it == snap.coverage.end() || it->first > p))
            {
                pr.active = true;
                pr.start = p;
                pr.count = pr.length = 0;
                pr.x1 = pr.x2 = pr.sxx = 0.0;
                pr.live = 0;
                // not the same place (a region in place that starts before its material), nor the next start of a
                // region found moved in this playback
                for (const auto& o : snap.onsets)
                    if (std::abs (o.at - p) >= silence && ! (pr.found && std::abs (p - o.at - pr.foundShift) < silence))
                        pr.candidates[std::size_t (pr.live++)] = Probe::Candidate { o.at, o.reference, 0.0, 0.0, 0.0, 0.0, 0, true };
                if (pr.live == 0) pr.active = false;
            }
        }
        pr.zeros = sound ? 0 : std::min (pr.zeros + 1, silence);
        if (! pr.active) continue;

        const double x = in1 != nullptr ? 0.5 * (double (a) + double (b)) : double (a);
        pr.x1 += c * (x - pr.x1);
        pr.x2 += c * (pr.x1 - pr.x2);
        pr.sxx += pr.x2 * pr.x2;
        const auto k = p - pr.start;
        for (int j = 0; j < pr.live; ++j)
        {
            auto& cand = pr.candidates[std::size_t (j)];
            const auto& r = snap.references[cand.reference];
            const auto f = cand.at - r.offset + k;
            double y = 0.0;
            if (f >= 0 && f < (std::int64_t) r.audio->numFrames())
            {
                for (const auto& ch : r.audio->channels) y += double (ch[std::size_t (f)]);
                y /= double (r.audio->channels.size());
            }
            cand.y1 += c * (y - cand.y1);
            cand.y2 += c * (cand.y1 - cand.y2);
            cand.syy += cand.y2 * cand.y2;
            cand.sxy += pr.x2 * cand.y2;
        }
        ++pr.length;
        if (++pr.count < matchWindow) continue;

        // judge the window for each candidate still in the running
        const double ex = pr.sxx / pr.count;
        const Probe::Candidate* found = nullptr;
        for (int j = 0; j < pr.live;)
        {
            auto& cand = pr.candidates[std::size_t (j)];
            const double ey = cand.syy / pr.count;
            bool other = false;
            if (std::max (ex, ey) > matchLoud)
            {
                if (std::min (ex, ey) > matchLoud)
                {
                    const double rho = cand.sxy / std::sqrt (pr.sxx * cand.syy);
                    if (rho > probeRho) ++cand.same;
                    else other = true;
                }
                else
                    other = std::min (ex, ey) < std::max (ex, ey) * mutedRatio;
            }
            cand.syy = cand.sxy = 0.0;
            if (std::abs (cand.y1) < denormalFloor) cand.y1 = 0.0;
            if (std::abs (cand.y2) < denormalFloor) cand.y2 = 0.0;
            if (other)
            {
                cand = pr.candidates[std::size_t (--pr.live)]; // out of the running
                continue;
            }
            if (cand.same >= probeSameWindows && found == nullptr) found = &cand;
            ++j;
        }
        pr.sxx = 0.0;
        pr.count = 0;
        if (std::abs (pr.x1) < denormalFloor) pr.x1 = 0.0;
        if (std::abs (pr.x2) < denormalFloor) pr.x2 = 0.0;
        if (found != nullptr)
        {
            // Not news where the place it was transferred at was already found to play other audio (the host
            // calls the plugin there too and the move was reported there).
            const auto cell = found->at / matchCellSamples;
            const bool known = std::any_of (matchStates.begin(), matchStates.end(), [&] (const MatchState& m)
            {
                return m.cell == cell && m.serial == snap.referenceSerial && m.mismatch;
            });
            if (! known) reportMismatch (double (found->at) / sr, double (pr.start) / sr);
            pr.found = true;
            pr.foundShift = pr.start - found->at;
            pr.active = false;
        }
        else if (pr.live == 0 || pr.length >= (int) std::lround (probeSeconds * sr))
            pr.active = false;
    }
}

void Engine::processChunk (float* out0, float* out1, int n, const HostTransport* host, std::int64_t hostPos, const MixSnapshot* snap,
                           bool ownsRecorder, double nowMs, bool nonRealtime)
{
    float* mixL = scratch.get();
    float* mixR = mixL + scratchSize;
    float* cover = mixR + scratchSize; // 1 where the mix replaces the input (plugin), per sample
    float* audL = cover + scratchSize;
    float* audR = audL + scratchSize;
    float* reference = audR + scratchSize; // host match check: what the input should be ...
    float* known = reference + scratchSize; // ... 1 where that was recorded
    float* ceiling = known + scratchSize; // plugin: the most cover may be, per sample (see handOverInSilence)
    std::fill_n (mixL, n, 0.0f);
    std::fill_n (mixR, n, 0.0f);
    std::fill_n (cover, n, 0.0f);
    std::fill_n (audL, n, 0.0f);
    std::fill_n (audR, n, 0.0f);
    std::fill_n (ceiling, n, 1.0f);

    const double sr = audioRate.load (std::memory_order_relaxed);
    const bool hostPlaying = host != nullptr && host->playing;
    const std::int64_t playedTo = playPos; // where the last block played up to (the stop fade continues there)
    // plugin: the edited audio and the input are crossfaded linearly over 5 ms wherever one replaces the other
    const float coverStep = float (1.0 / (0.005 * sr));
    const auto materialInset = (std::int64_t) std::llround (0.008 * sr);

    // an offline render that goes on where the last block ended stays cut (see checkHostMatch)
    if (! (nonRealtime && hostPlaying && hostPos == playedTo)) renderCut = false;

    // A playback start (or the host's first call after it skipped this track: Logic calls a track only from about
    // half a second before a region) where the host plays digital silence: the edits there (e.g. "Play Edits
    // Anyway" over the old place of a moved region, R4-01) fade in from that silence over 20 ms instead of the 5 ms
    // crossfade with the host's audio, and from the silence (not from a cover left over from where the host
    // stopped calling without a stopped block). Only a real jump counts: hosts whose position does not advance by
    // exactly the block (seconds only, a play rate other than 1) must not restart the fade at every block.
    const auto jump = std::max<std::int64_t> (n, std::llround (0.01 * sr));
    if (host != nullptr && hostPlaying && (! wasActive || std::llabs (hostPos - playedTo) > jump))
    {
        bool silent = true;
        for (int i = 0; i < std::min (n, handoverRun) && silent; ++i)
            silent = std::abs (out0[i]) <= handoverQuiet && (out1 == nullptr || std::abs (out1[i]) <= handoverQuiet);
        slowStartLeft = silent ? (int) std::lround (slowStartSeconds * sr) : 0;
        if (silent) coverState = 0.0f;
    }

    // ---- where are we ----
    if (host != nullptr)
    {
        if (hostPlaying)
        {
            playPos = hostPos;
            if (playing.load (std::memory_order_relaxed)) playing.store (false);
        }
        else if (hostPos != lastHostIdlePos)
        {
            lastHostIdlePos = hostPos; // the host's cursor was moved while stopped: follow it
            if (! playing.load (std::memory_order_relaxed)) playPos = std::max<std::int64_t> (0, hostPos);
        }
    }
    const double locateTo = pendingLocate.exchange (nan);
    if (! std::isnan (locateTo) && ! hostPlaying) playPos = std::max<std::int64_t> (0, (std::int64_t) std::llround (locateTo * sr));

    // ---- transfer recording ----
    // Only realtime playback records (R1b-06): an offline bounce or freeze renders the edits, as if disarmed,
    // and leaves the transfer and the document alone. (A bounce over material would otherwise be recorded over
    // it: the exported file would be the dry input and the edits there would be gone.)
    bool armed = transferArmed.load (std::memory_order_relaxed) && ! nonRealtime;
    // ... but the user may have armed it to transfer with a bounce: counted, so the UI can say why nothing was recorded
    if (hostPlaying && nonRealtime && transferArmed.load (std::memory_order_relaxed))
        armedBounceBlocks.fetch_add (1, std::memory_order_relaxed);
    if (ownsRecorder)
    {
        if (hostPlaying && nonRealtime)
        {
            recorder.endPass();
            take.resumable = false; // a bounce is not the playback that a take ended by the watchdog belonged to
        }
        else if (hostPlaying)
        {
            if (! armed && take.resumable)
            {
                // The watchdog ended the take while the host was silent. If this block is where playback that
                // went on all along would be now, the host never stopped (it skipped this track for a while,
                // e.g. between two regions): the take goes on. Anything else is a new playback.
                const double elapsed = std::max (0.0, nowMs - take.lastWallMs) * 0.001;
                const double predicted = double (take.lastEnd) + elapsed * sr;
                const bool continues = playPos >= take.lastEnd
                                       && std::abs (double (playPos) - predicted) <= (0.5 + 0.02 * elapsed) * sr;
                take.resumable = false;
                if (continues && armSerial.load() == take.resumeSerial)
                {
                    transferArmed.store (true);
                    armed = true;
                }
            }
            if (armed)
            {
                const float* input[2] = { out0, out1 != nullptr ? out1 : out0 };
                recorder.record (input, out1 != nullptr ? 2 : 1, n, playPos, sr);
                take.active = true;
                takeActive.store (true, std::memory_order_relaxed);
                take.serial = armSerial.load();
                take.lastEnd = playPos + n;
                take.lastWallMs = nowMs;
            }
            else
                recorder.endPass();
        }
        else
            endTake (false); // the host stopped: the take is over
        recordingNow.store (recorder.isRecording(), std::memory_order_relaxed);
    }

    // ---- mix ----
    const bool local = ! hostPlaying && playing.load (std::memory_order_relaxed);
    const bool active = hostPlaying || local;
    const int fade = std::min (n, 256);
    // the host plays what was transferred? (not while recording: the input is heard then anyway)
    const bool comparing = hostPlaying && ! armed && snap != nullptr && ! snap->references.empty();
    const bool checking = comparing && matchCheckOn.load (std::memory_order_relaxed);
    if (active && snap != nullptr)
    {
        const auto cycleFrom = (std::int64_t) std::llround (cycleStart.load (std::memory_order_relaxed) * sr);
        const auto cycleTo = (std::int64_t) std::llround (cycleEnd.load (std::memory_order_relaxed) * sr);
        const bool cycling = local && cycleOn.load (std::memory_order_relaxed) && cycleTo - cycleFrom >= 64;
        int done = 0;
        while (done < n)
        {
            const bool wrapping = cycling && playPos < cycleTo;
            if (local && ! wrapping && playPos >= snap->endSample)
            {
                playing.store (false); // end of the document
                break;
            }
            std::int64_t segment = n - done;
            if (wrapping) segment = std::min (segment, cycleTo - playPos);
            else if (local) segment = std::min (segment, snap->endSample - playPos);
            mixSegment (*snap, playPos, int (segment), done, n);

            // which of these samples lie inside the coverage (cover was cleared above)
            const std::int64_t segmentEnd = playPos + segment;
            if (comparing)
            {
                std::fill_n (reference, segment, 0.0f);
                std::fill_n (known, segment, 0.0f);
                for (const auto& r : snap->recorded)
                    if (r.first < segmentEnd && r.second > playPos)
                        std::fill (known + (std::max (playPos, r.first) - playPos), known + (std::min (segmentEnd, r.second) - playPos), 1.0f);
                for (const auto& r : snap->references)
                {
                    const auto frames = (std::int64_t) r.audio->numFrames();
                    const auto a = std::max (playPos, r.offset), b = std::min (segmentEnd, r.offset + frames);
                    const auto& channels = r.audio->channels;
                    const float scale = 1.0f / float (channels.size());
                    for (const auto& ch : channels)
                        for (auto p = a; p < b; ++p) reference[p - playPos] += ch[std::size_t (p - r.offset)] * scale;
                }
            }
            // Cover rises over the first 5 ms of a range and falls over its last 5 ms: the crossfade between the
            // input and the edited audio lies wholly inside the range, where the edited audio exists. (At the end
            // of transferred material, e.g. a transfer stopped in the middle of a note, the edited audio stops
            // dead; a crossfade after the end would fade the input in from silence there.) At an edge of the
            // material it lies another 8 ms further inside: there the renderer fades a note in (out) from silence
            // over 8 ms, and the host may have faded its audio in when it started the take (R3-05); the input plays
            // there instead.
            const auto fillCover = [&] (std::int64_t from, std::int64_t to, std::size_t range, float level)
            {
                const auto& r = snap->coverage[range];
                const auto edges = snap->coverageMaterialEdges[range];
                const auto first = r.first + ((edges & 1) != 0 ? materialInset : 0), last = r.second - ((edges & 2) != 0 ? materialInset : 0);
                float* c = cover + done + (from - playPos);
                for (auto q = from; q < to; ++q)
                    *c++ = level * std::clamp (std::min (float (q - first + 1) * coverStep, float (last - q) * coverStep), 0.0f, 1.0f);
            };
            auto it = std::partition_point (snap->coverage.begin(), snap->coverage.end(),
                                            [this] (const std::pair<std::int64_t, std::int64_t>& r) { return r.second <= playPos; });
            for (std::int64_t p = playPos; it != snap->coverage.end() && it->first < segmentEnd; ++it)
            {
                const auto a = std::max (p, it->first), b = std::min (segmentEnd, it->second);
                if (b <= a) continue;
                if (checking && snap->coverageChecked[std::size_t (it - snap->coverage.begin())] != 0)
                {
                    // Judged before these samples are played: a verdict reached inside the block counts for all of
                    // it (within one cell).
                    for (auto q = a; q < b;)
                    {
                        const auto cell = q / matchCellSamples;
                        const auto e = std::min (b, (cell + 1) * matchCellSamples);
                        auto& m = matchStateFor (cell, snap->referenceSerial, q);
                        const int at = int (q - playPos);
                        const bool passThrough = checkHostMatch (m, out0 + done + at, out1 != nullptr ? out1 + done + at : nullptr,
                                                                 reference + at, known + at, int (e - q), q, nonRealtime);
                        fillCover (q, e, std::size_t (it - snap->coverage.begin()), passThrough ? 0.0f : 1.0f);
                        q = e;
                    }
                }
                else
                    fillCover (a, b, std::size_t (it - snap->coverage.begin()), 1.0f);
                p = b;
            }
            if (comparing)
            {
                const float* in1 = out1 != nullptr ? out1 + done : nullptr;
                handOverInSilence (*snap, out0 + done, in1, mixL + done, mixR + done, reference, cover + done, ceiling + done, int (segment), playPos);
                if (checking && ! snap->onsets.empty()) probeMovedAudio (*snap, out0 + done, in1, int (segment), playPos);
            }
            playPos += segment;
            done += int (segment);
            if (wrapping && playPos >= cycleTo) playPos = cycleFrom;
        }
        for (const auto& t : snap->tracks)
        {
            t.state->left = t.left;
            t.state->right = t.right;
            t.state->primed = true;
        }
        if (! wasActive && host == nullptr) // start: short fade in (a plugin crossfades from its input instead, see cover)
            for (int i = 0; i < fade; ++i)
            {
                const float g = float (i) / float (fade);
                mixL[i] *= g;
                mixR[i] *= g;
            }
    }
    else if (! active && wasActive && snap != nullptr)
    {
        // stop: let the audio at the stop position fade out instead of cutting it (where it was playing: the
        // host may have moved its cursor back to where playback started with this very block)
        mixSegment (*snap, playedTo, fade, 0, n);
        for (int i = 0; i < fade; ++i)
        {
            const float g = 1.0f - float (i + 1) / float (fade);
            mixL[i] *= g;
            mixR[i] *= g;
            cover[i] = host != nullptr ? g * lastCoverTarget : 0.0f;
        }
    }
    wasActive = active;

    // ---- audition of a single note ----
    if (const Audition* a = audition.load (std::memory_order_seq_cst))
    {
        if (a->cache->sampleRate() == sr)
        {
            if (a->serial != auditionPlaying)
            {
                // An audition is meant for now. One that the host did not let start soon (it was not calling,
                // e.g. Logic with the transport stopped, or the plugin was bypassed) would otherwise play into
                // whatever comes next, such as the start of a bounce; an offline bounce never plays one.
                auditionPlaying = a->serial;
                const bool stale = nonRealtime || nowMs - a->requestedMs > hostTimeoutMs();
                auditionPos = stale ? a->end : a->start;
            }
            if (auditionPos < a->end)
            {
                const int count = int (std::min<std::int64_t> (n, a->end - auditionPos));
                a->cache->addTo (auditionPos, count, audL, audR, a->left, 0.0f, a->right, 0.0f);
                const float fadeLength = float (std::max (1.0, 0.003 * sr));
                for (int i = 0; i < count; ++i)
                {
                    const std::int64_t p = auditionPos + i;
                    const float g = std::min ({ 1.0f, float (p - a->start + 1) / fadeLength, float (a->end - p) / fadeLength });
                    audL[i] *= g;
                    audR[i] *= g;
                }
                auditionPos += count;
            }
        }
    }

    // ---- output ----
    const float masterTarget = float (dbToGain (double (masterDb.load (std::memory_order_relaxed))));
    if (masterCurrent < 0.0f) masterCurrent = masterTarget;
    float master = masterCurrent;
    const float masterStep = (masterTarget - masterCurrent) / float (n);
    float peak0 = 0.0f, peak1 = 0.0f;

    if (host != nullptr)
    {
        // plugin: crossfade between the input and the edited audio at the borders of the material (cover[] has
        // the ramps; this follows them and makes any other change of cover, e.g. a host match verdict, a ramp too)
        const bool passThrough = armed && hostPlaying; // while recording a transfer the input is heard
        const float slowStep = float (1.0 / (slowStartSeconds * sr));
        float c = coverState;
        for (int i = 0; i < n; ++i)
        {
            const float target = passThrough ? 0.0f : cover[i];
            // the slow fade-in is for the host's silence only: where the input has sound (a note just after the
            // playback start) the edits replace it over the usual crossfade
            if (slowStartLeft > 0 && (std::abs (out0[i]) > handoverQuiet || (out1 != nullptr && std::abs (out1[i]) > handoverQuiet)))
                slowStartLeft = 0;
            const float up = slowStartLeft > 0 ? slowStep : coverStep;
            if (slowStartLeft > 0) --slowStartLeft;
            c = std::min (c + std::clamp (target - c, -coverStep, up), ceiling[i]);
            if (out1 != nullptr)
            {
                out0[i] = out0[i] * (1.0f - c) + (mixL[i] * c + audL[i]) * master;
                out1[i] = out1[i] * (1.0f - c) + (mixR[i] * c + audR[i]) * master;
                peak1 = std::max (peak1, std::abs (out1[i]));
            }
            else
                out0[i] = out0[i] * (1.0f - c) + 0.5f * ((mixL[i] + mixR[i]) * c + audL[i] + audR[i]) * master;
            peak0 = std::max (peak0, std::abs (out0[i]));
            master += masterStep;
        }
        coverState = c;
        if (active) lastCoverTarget = passThrough ? 0.0f : cover[n - 1];
    }
    else
    {
        for (int i = 0; i < n; ++i)
        {
            if (out1 != nullptr)
            {
                out0[i] = (mixL[i] + audL[i]) * master;
                out1[i] = (mixR[i] + audR[i]) * master;
                peak1 = std::max (peak1, std::abs (out1[i]));
            }
            else
                out0[i] = 0.5f * (mixL[i] + mixR[i] + audL[i] + audR[i]) * master;
            peak0 = std::max (peak0, std::abs (out0[i]));
            master += masterStep;
        }
    }
    masterCurrent = masterTarget;
    if (out1 == nullptr) peak1 = peak0;
    if (peak0 > peakLeft.load (std::memory_order_relaxed)) peakLeft.store (peak0, std::memory_order_relaxed);
    if (peak1 > peakRight.load (std::memory_order_relaxed)) peakRight.store (peak1, std::memory_order_relaxed);
    positionSeconds.store (double (playPos) / sr, std::memory_order_relaxed);
}

// ---- project -----------------------------------------------------------------------------------

ProjectData Engine::projectData() const
{
    ProjectData data;
    data.state = theSession.state();
    data.settings.activeTrack = theSession.activeTrackId();
    data.settings.selection = theSession.selection();
    data.settings.snap = theSession.snap();
    data.settings.masterGainDb = masterDb.load();
    data.settings.cycleEnabled = cycleOn.load();
    data.settings.cycleStart = cycleStart.load();
    data.settings.cycleEnd = cycleEnd.load();
    data.settings.position = position();
    data.settings.uiState = const_cast<Session&> (theSession).uiState().createCopy(); // a private copy: ValueTrees share their data
    return data;
}

void Engine::saveState (juce::MemoryBlock& dest)
{
    const bool messageThread = isMessageThreadOrNone();
    std::shared_ptr<const ProjectData> data;
    {
        const std::lock_guard<std::mutex> lock (publishedMutex);
        // a load that has not been applied yet is the state now: the host must get back what it gave
        data = pendingLoad != nullptr ? pendingLoad : (messageThread ? nullptr : published);
    }
    if (data == nullptr && messageThread)
    {
        writeProject (projectData(), dest, &blobCache);
        return;
    }
    if (data != nullptr) writeProject (*data, dest, &blobCache);
}

juce::Result Engine::loadState (const void* data, std::size_t size)
{
    auto project = std::make_shared<ProjectData>();
    const auto result = readProject (data, size, *project);
    if (result.failed()) return result;
    if (isMessageThreadOrNone())
    {
        applyProject (std::move (*project));
        return result;
    }
    // Deferred to the message thread. Until then (and from then on) saveState() returns this state, so a host that
    // asks for the state right after restoring it (e.g. when it re-creates the plugin after a sample rate change)
    // never gets the state from before the load (R1b-02).
    {
        const std::lock_guard<std::mutex> lock (publishedMutex);
        pendingLoad = project;
        published = project;
    }
    juce::MessageManager::callAsync ([this, project, stillAlive = alive]
    {
        if (! stillAlive->load()) return;
        {
            // Checked and cleared in one step: a load given after this point sets pendingLoad again, and its own
            // callback (queued after this one) applies it, so the last state the host gave is the one that stays.
            const std::lock_guard<std::mutex> lock (publishedMutex);
            if (pendingLoad != project) return; // a later load (or a load on the message thread) replaced it
            pendingLoad.reset();
        }
        if (deferredLoadCheckedHook) deferredLoadCheckedHook();
        applyLoadedProject (*project); // a copy: `published` still points to it until the load publishes its own
    });
    return result;
}

void Engine::applyProject (ProjectData project)
{
    {
        const std::lock_guard<std::mutex> lock (publishedMutex);
        pendingLoad.reset(); // this load is the latest: a deferred one that has not run yet is out of date
    }
    applyLoadedProject (std::move (project));
}

void Engine::applyLoadedProject (ProjectData project)
{
    cancelAllJobs();
    analysisCancelled.clear();
    // A pass recorded for the old project (still being recorded, or waiting in the recorder's queue) must not
    // be merged into the new one.
    setTransferArmed (false);
    // the check is on again for the loaded project (the load rebuilds the snapshot)
    matchCheckOn.store (true);
    ++referenceSerial;
    mismatchPending.clear();
    mismatchAcknowledged.clear();
    discardPassesUpTo = recorder.lastPassId();
    assembly.reset();
    stop();
    stopAudition();
    masterDb.store (project.settings.masterGainDb);
    project.state.masterGainDb = project.settings.masterGainDb;
    cycleOn.store (project.settings.cycleEnabled);
    cycleStart.store (project.settings.cycleStart);
    cycleEnd.store (project.settings.cycleEnd);
    theSession.setSnap (project.settings.snap);
    // a private copy: ValueTrees share their data, and `project` may be the state published for saveState() on
    // the host's thread (a deferred load), which must not change under it while the UI edits its own tree
    theSession.uiState() = project.settings.uiState.isValid() ? project.settings.uiState.createCopy() : juce::ValueTree ("UI");
    locate (project.settings.position);
    theSession.reset (std::move (project.state), project.settings.activeTrack, std::move (project.settings.selection));
    // the host gave us this state (or it was opened from a file): not a change to report to the host
    notifiedRevision = stateRevision;
    // a mismatch found for the old project (not polled yet, or judged against its snapshot until now) is not the
    // new project's
    mismatchPolled = mismatchSerial.load();
}

juce::Result Engine::saveProject (const juce::File& file)
{
    const auto result = saveProjectFile (file, projectData(), &blobCache);
    if (result.failed()) return result;
    currentFile = file;
    theSession.markSaved();
    theSession.notify ([] (SessionListener& l) { l.projectFileChanged(); });
    return result;
}

juce::Result Engine::loadProject (const juce::File& file)
{
    ProjectData project;
    const auto result = loadProjectFile (file, project);
    if (result.failed()) return result;
    applyProject (std::move (project));
    currentFile = file;
    theSession.notify ([] (SessionListener& l) { l.projectFileChanged(); });
    return result;
}

void Engine::newProject()
{
    applyProject ({});
    currentFile = juce::File();
    theSession.notify ([] (SessionListener& l) { l.projectFileChanged(); });
}

// ---- export ------------------------------------------------------------------------------------

bool Engine::startExport (const ExportOptions& options)
{
    if (exportRunning.load()) return false;
    if (exportThread.joinable()) exportThread.join();
    exportRunning.store (true);
    exportCancel.store (false);
    exportDone.store (false);
    exportProgressValue.store (0.0f);
    exportThread = std::thread ([this, doc = document(), extras = theSession.state().extras, options]
    {
        exportThreadResult = exportAudio (doc, options, [this] (float p)
        {
            exportProgressValue.store (p);
            return ! exportCancel.load();
        }, &sourceCache, &extras);
        exportDone.store (true);
    });
    // Tell the listeners now: a short export may be over before update() next looks, and they would otherwise
    // never see it running (and so never notice that it finished).
    sentExporting = true;
    sentExportProgress = 0.0f;
    theSession.notify ([] (SessionListener& l) { l.exportProgressChanged(); });
    return true;
}

void Engine::cancelExport() { exportCancel.store (true); }
} // namespace vm
