// Render cache: the rendered audio of each track at the playback sample rate, kept up to date in the background.
#pragma once
#include "AudioEpoch.h"
#include "Core/DSP/Renderer.h"
#include "EngineTypes.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

namespace vm
{
/**
    Rendered audio of one track on the timeline, stored as fixed-size blocks (block b holds the timeline
    samples [b * blockSize, (b + 1) * blockSize) at the cache's sample rate). A missing block is silence.

    Blocks are immutable. A re-rendered block replaces the old one by an atomic pointer swap, so the audio
    thread always reads either the previous or the new audio of a block and never waits.
*/
class TrackCache
{
public:
    static constexpr int blockSize = 8192;
    static constexpr std::int64_t maxBlocks = 1024 * 1024; // about 49 hours at 48 kHz

    struct Block
    {
        std::vector<float> samples; // numChannels * blockSize, channel after channel
    };

    TrackCache (double sampleRate, int numChannels);
    ~TrackCache();

    double sampleRate() const noexcept { return rate; }
    int numChannels() const noexcept { return channels; } // 1 or 2

    /** Audio thread (inside an AudioEpoch block), or any thread that excludes writers. Null = silence. */
    const Block* block (std::int64_t index) const noexcept;

    /** Audio thread. Adds the timeline samples [start, start + num) to destL / destR with a linear gain ramp
        (gain of sample i is gain + i * step). A mono cache feeds both sides. No locks, no allocation. */
    void addTo (std::int64_t start, int num, float* destL, float* destR,
                float gainL, float stepL, float gainR, float stepR) const noexcept;

    /** Writer threads (serialised by the RenderManager). Null = silence. */
    void setBlock (std::int64_t index, std::unique_ptr<Block>, AudioEpoch&);

private:
    static constexpr int tableSize = 1024;
    struct Table { std::array<std::atomic<Block*>, tableSize> blocks; };

    const double rate;
    const int channels;
    std::array<std::atomic<Table*>, tableSize> tables; // allocated on demand, freed with the cache
};

/** The source ranges of a track that hold material (TrackExtra::material, sorted and merged), for
    RenderRequest::material. Empty (= all of the track's audio) without extras or material ranges. */
std::vector<SourceRange> renderMaterial (const std::map<TrackId, TrackExtra>* extras, TrackId);

/** Thread-safe store of PreparedSource objects, so that undo / redo and export do not prepare a source twice. */
class SourceCache
{
public:
    /** Blocking (calls prepareSource on a miss). Any non-audio thread. */
    std::shared_ptr<const PreparedSource> get (std::shared_ptr<const AudioData>, std::shared_ptr<const PitchTrack>);
    void clear();

private:
    struct Entry
    {
        std::shared_ptr<const AudioData> audio;
        std::shared_ptr<const PitchTrack> pitch;
        std::shared_ptr<const PreparedSource> source;
    };
    std::mutex mutex;
    std::vector<Entry> entries; // most recently used last
};

/**
    Keeps a TrackCache per track up to date. Worker threads call vm::renderTrack for the blocks that edits
    invalidated, nearest to the priority position (the playhead) first, and prepare the PreparedSource of a
    track whenever its audio or analysis changes.

    Threading: sync(), setSampleRate() are for the message thread; the rest is safe from any non-audio thread.
    The audio thread never calls into this class; it reads the TrackCache objects handed to it.
*/
class RenderManager
{
public:
    RenderManager (AudioEpoch&, SourceCache&, int numThreads);
    ~RenderManager();

    /** Discards all rendered audio and renders again at the new rate. Returns true if the rate changed. */
    bool setSampleRate (double);
    double sampleRate() const noexcept { return rate.load(); }

    /** Brings the render inputs in line with the document and schedules the given ranges (plus whole tracks
        whose audio, analysis, offset or material changed). extras (may be null) give the tracks' material.
        Returns true if a track got a new TrackCache object, in which case the caller must hand the new caches
        to the audio thread. */
    bool sync (const Document&, const std::vector<TrackRange>& dirty, const std::map<TrackId, TrackExtra>* extras = nullptr);

    /** The cache of a track (null if unknown). Stable until sync() / setSampleRate() return true. */
    std::shared_ptr<TrackCache> cacheFor (TrackId) const;

    /** Timeline position (seconds) around which blocks are rendered first. Any thread. */
    void setPriorityTime (double seconds) noexcept { priority.store (seconds); }

    /** Number of blocks (and sources to prepare) still to do. 0 = the cache matches the document. Any thread. */
    int pendingWork() const noexcept { return pending.load(); }
    /** Increments whenever a block was replaced; lets a UI notice that rendered audio changed. */
    std::uint64_t renderCounter() const noexcept { return counter.load(); }

    /** Blocks until everything is rendered or the timeout passed. Returns true if idle. Not for the audio thread. */
    bool waitUntilIdle (int timeoutMs) const;
    /** True if no block touching the timeline range [start, end) is waiting to be rendered. Takes a lock. */
    bool isRangeClean (double start, double end) const;

    /** Tests only: while paused, the workers start no new work (blocks being rendered finish); scheduled work
        stays pending. Any thread but the audio thread. */
    void setPaused (bool);

    /** Copies rendered audio (timeline samples at the cache rate) of a track; out gets the cache's channels.
        For tests and displays. Returns false if the track is unknown. */
    bool read (TrackId, std::int64_t startSample, int numSamples, std::vector<std::vector<float>>& out) const;

private:
    struct TrackState
    {
        std::shared_ptr<TrackCache> cache;
        std::shared_ptr<const AudioData> audio;
        std::shared_ptr<const PitchTrack> pitch;
        std::shared_ptr<const PreparedSource> source;
        std::shared_ptr<const std::vector<Note>> notes;
        std::shared_ptr<const std::vector<SourceRange>> removed;
        std::shared_ptr<const std::vector<SourceRange>> material;
        double offset = 0.0;
        double loTime = 0.0, hiTime = 0.0; // extent of the track's material on the timeline at the last sync
        std::set<std::int64_t> dirty;
        std::int64_t extentLo = 0, extentHi = -1; // blocks ever scheduled for this cache
        bool needsPrepare = false;
        bool preparing = false;
    };
    struct Slot
    {
        TrackId track = 0;
        std::int64_t block = -1;
        bool busy = false;
        std::atomic<bool> cancel { false };
    };

    void run (Slot&);
    void newCache (TrackId, TrackState&, int channels);
    void markBlocks (TrackId, TrackState&, std::int64_t first, std::int64_t last);
    void markTime (TrackId, TrackState&, double start, double end);
    void markWhole (TrackId, TrackState&);
    void updatePending();

    AudioEpoch& epoch;
    SourceCache& sources;
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::map<TrackId, TrackState> tracks;
    std::vector<std::unique_ptr<Slot>> slots;
    std::vector<std::thread> threads;
    bool quit = false;
    bool paused = false;
    std::atomic<double> rate { 44100.0 };
    std::atomic<double> priority { 0.0 };
    std::atomic<int> pending { 0 };
    std::atomic<std::uint64_t> counter { 0 };
};
} // namespace vm
