// Transfer in a host, the way hosts really call plugins: takes that end with a "stopped" block, takes that end
// because the host simply stops calling (Logic does that on a track without regions under the playhead),
// disarming after a take, a take that goes on across a stretch the host skipped, local play while the host is
// stopped, and passes vs. saving and loading the state.
#include "EngineTestKit.h"
#include <atomic>
#include <functional>
#include <utility>
#include <thread>

using namespace vm;
using namespace vmtest;

namespace
{
constexpr double rate = 44100.0;
constexpr int blockSize = 512;
constexpr double blockMs = 1000.0 * blockSize / rate;

// the engines in these tests run on a fake clock, moved by the simulated host and by the tests
std::atomic<double> fakeNow { 1000.0 };
double fakeClock() { return fakeNow.load(); }
void advanceClock (double ms) { fakeNow.store (fakeNow.load() + ms); }

Engine::Options hostedOptions()
{
    auto o = manualOptions();
    o.hosted = true;
    o.clock = &fakeClock;
    return o;
}

/** A host that calls Engine::process like a plugin host: one block per call, the clock moving in real time. */
struct SimHost
{
    explicit SimHost (Engine& e) : engine (e), buffer (2, blockSize)
    {
        engine.prepare (rate, blockSize);
        engine.update(); // stocks the recorder, as the engine's timer does right after construction
    }

    /** One block at pos (host playing or not) with the signal `tag` as input; returns channel 0 of the output. */
    std::vector<float> block (bool playing, int tag)
    {
        HostTransport h;
        h.playing = playing;
        h.hasTimeSamples = true;
        h.timeSamples = pos;
        h.timeSeconds = double (pos) / rate;
        h.bpm = 120.0;
        for (int i = 0; i < blockSize; ++i)
        {
            buffer.setSample (0, i, signalAt (tag, pos + i));
            buffer.setSample (1, i, 0.5f * signalAt (tag, pos + i));
        }
        engine.process (buffer, &h, offline);
        const std::vector<float> out (buffer.getReadPointer (0), buffer.getReadPointer (0) + blockSize);
        if (playing) pos += blockSize;
        advanceClock (blockMs);
        return out;
    }
    /** Plays from pos for about `seconds`; the message thread runs every few blocks. recordedAll / recordedAny
        (optional) are and-ed / or-ed with "the engine was recording" after each block. */
    void play (double seconds, int tag, bool* recordedAll = nullptr, bool* recordedAny = nullptr)
    {
        const int blocks = int (seconds * rate / blockSize);
        for (int k = 0; k < blocks; ++k)
        {
            block (true, tag);
            if (recordedAll != nullptr) *recordedAll = *recordedAll && engine.isRecording();
            if (recordedAny != nullptr) *recordedAny = *recordedAny || engine.isRecording();
            if (k % 8 == 0) engine.update();
        }
    }
    void stopped (int blocks = 3)
    {
        for (int k = 0; k < blocks; ++k) block (false, 1);
    }
    /** The host does not call process() for a while (the message thread keeps running). */
    void silence (double ms)
    {
        for (double t = 0.0; t < ms; t += 50.0)
        {
            advanceClock (std::min (50.0, ms - t));
            engine.update();
        }
    }

    Engine& engine;
    juce::AudioBuffer<float> buffer;
    std::int64_t pos = 0;
    bool offline = false; // an offline bounce (process()'s nonRealtime)
};

const Track* onlyTrack (const Engine& e) { return e.document().tracks.size() == 1 ? &e.document().tracks.front() : nullptr; }
} // namespace

VM_TEST ("transfer: a take ends when the host stops calling process, and the transfer disarms (R1-01)")
{
    Engine engine (hostedOptions());
    SimHost host (engine);
    CHECK (engine.isHosted());

    engine.setTransferArmed (true);
    bool all = true;
    host.play (1.5, 3, &all);
    CHECK (all && engine.isHostPlaying());
    const auto recordedFrames = host.pos;

    // Logic: past the end of the region the track is no longer processed, then the user stops. No block with
    // the host stopped ever arrives.
    host.silence (300.0);
    CHECK (engine.isRecording()); // a short pause between calls is not the end
    host.silence (400.0);
    CHECK (! engine.isRecording());
    CHECK (! engine.isHostPlaying());
    CHECK (! engine.isTransferArmed());
    CHECK (pumpUntil (engine, [&] { return engine.isAnalysing(); }, 2000));
    CHECK (settle (engine));
    const auto* t = onlyTrack (engine);
    CHECK (t != nullptr);
    if (t == nullptr) return;
    CHECK (t->audio != nullptr && std::int64_t (t->audio->numFrames()) == recordedFrames);
    CHECK (! t->notes.empty());
    CHECK (engine.session().undoName() == "Transfer");
    const auto audioBefore = t->audio;

    // later the user plays the song again from the start: that is a new playback, not recorded
    host.silence (3000.0);
    host.pos = 0;
    bool any = false;
    host.play (0.5, 4, nullptr, &any);
    CHECK (! any && ! engine.isTransferArmed());
    host.stopped();
    CHECK (settle (engine));
    CHECK (onlyTrack (engine) != nullptr && onlyTrack (engine)->audio == audioBefore);
}

VM_TEST ("transfer: a stopped block ends the take and disarms; the next playback plays the edits (R1-02)")
{
    Engine engine (hostedOptions());
    SimHost host (engine);
    engine.setTransferArmed (true);
    host.play (1.5, 3);
    CHECK (engine.isRecording());
    host.stopped (1); // the host tells the plugin, late or not: one block is enough
    CHECK (! engine.isRecording() && ! engine.isTransferArmed());
    CHECK (settle (engine));
    const auto* t = onlyTrack (engine);
    CHECK (t != nullptr && ! t->notes.empty());
    if (t == nullptr || t->notes.empty()) return;
    const auto id = t->id;
    const auto audioBefore = t->audio;
    const auto noteId = t->notes.front().id;
    const auto noteStart = t->notes.front().start, noteEnd = t->notes.front().end;
    engine.session().perform ("Pitch", [&] (Document& d) { d.findTrack (id)->findNote (noteId)->pitchShift = 2.0f; return RenderRanges(); });
    CHECK (settle (engine));

    // play it again in the host (the same audio): nothing is recorded, the edited audio is heard
    host.pos = 0;
    bool any = false;
    const auto from = (std::int64_t) std::llround ((noteStart + 0.05) * rate);
    double worst = 0.0;
    int compared = 0;
    for (int k = 0; host.pos < (std::int64_t) std::llround (1.4 * rate); ++k)
    {
        const auto at = host.pos;
        const auto out = host.block (true, 3);
        any = any || engine.isRecording();
        if (k % 8 == 0) engine.update();
        if (at >= from && double (at + blockSize) / rate < noteEnd - 0.05)
        {
            std::vector<std::vector<float>> rendered;
            engine.readRenderedAudio (id, at, blockSize, rendered);
            for (int i = 0; i < blockSize; ++i)
                worst = std::max (worst, double (std::abs (out[std::size_t (i)] - rendered[0][std::size_t (i)])));
            ++compared;
        }
    }
    host.stopped();
    CHECK (! any && ! engine.isAnalysing());
    CHECK (compared > 3 && worst < 1.0e-5);
    CHECK (engine.document().findTrack (id)->audio == audioBefore);
    CHECK (engine.document().findTrack (id)->findNote (noteId)->pitchShift == 2.0f);

    // re-arming on purpose records over the edit: one undo step, reported to the UI
    const auto notices = engine.lastTransferNotice().serial;
    engine.setTransferArmed (true);
    host.pos = 0;
    host.play (1.5, 3);
    host.stopped();
    CHECK (settle (engine));
    CHECK (engine.lastTransferNotice().serial == notices + 1);
    CHECK (engine.lastTransferNotice().replacedEditedNotes == 1);
    CHECK (engine.document().findTrack (id)->findNote (noteId) == nullptr);
    engine.session().undo();
    CHECK (engine.document().findTrack (id)->findNote (noteId) != nullptr);
    CHECK (engine.document().findTrack (id)->findNote (noteId)->pitchShift == 2.0f);
}

VM_TEST ("transfer: a take goes on across a stretch the host skipped, e.g. up to the next region")
{
    Engine engine (hostedOptions());
    SimHost host (engine);
    engine.setTransferArmed (true);
    host.play (1.0, 3); // region 1

    // the host keeps playing but skips this track for 2 s: the watchdog ends the pass meanwhile
    host.silence (2000.0);
    CHECK (! engine.isRecording() && ! engine.isTransferArmed());

    // region 2: the host calls again where playback has got to by now
    host.pos += (std::int64_t) std::llround (2.0 * rate);
    const auto start2 = host.pos;
    bool all = true;
    host.play (1.0, 4, &all);
    CHECK (all && engine.isTransferArmed()); // re-armed by itself, recorded
    host.stopped();
    CHECK (! engine.isTransferArmed());
    CHECK (settle (engine));
    const auto* t = onlyTrack (engine);
    CHECK (t != nullptr);
    if (t == nullptr) return;
    const auto* extra = engine.session().trackExtra (t->id);
    CHECK (extra != nullptr && extra->material.size() == 2);
    CHECK (t->audio != nullptr && std::int64_t (t->audio->numFrames()) == host.pos);
    if (t->audio != nullptr && std::int64_t (t->audio->numFrames()) == host.pos)
        CHECK (t->audio->channels[0][std::size_t (start2 + 100)] == signalAt (4, start2 + 100));

    // the user disarming during such a gap wins: no automatic re-arm
    engine.setTransferArmed (true);
    host.play (0.5, 5);
    host.silence (1000.0);
    CHECK (! engine.isTransferArmed());
    engine.setTransferArmed (false);
    host.pos += (std::int64_t) std::llround (1.0 * rate);
    bool any = false;
    host.play (0.5, 5, nullptr, &any);
    CHECK (! any && ! engine.isTransferArmed());
    host.stopped();
    CHECK (settle (engine));
}

VM_TEST ("transfer: a host call that comes in while the watchdog ends the take keeps the take going")
{
    // the watchdog has found the host idle; just then the host's first call after a gap (the next region)
    // comes in and returns, before the watchdog takes the recorder
    std::function<void()> hostCallsNow;
    auto options = hostedOptions();
    options.watchdogIdleHook = [&] { if (hostCallsNow) std::exchange (hostCallsNow, nullptr)(); };
    Engine engine (options);
    SimHost host (engine);
    engine.setTransferArmed (true);
    host.play (1.0, 3);
    CHECK (engine.isRecording());

    // the host skips this track for 2 s; update() does not run meanwhile
    advanceClock (2000.0);
    host.pos += (std::int64_t) std::llround (2.0 * rate);
    hostCallsNow = [&] { host.block (true, 4); };
    engine.update();
    CHECK (! hostCallsNow); // the call came in at that moment
    CHECK (engine.isRecording() && engine.isTransferArmed() && engine.isHostPlaying());
    CHECK (engine.localPlayRefusals() == 0);
    bool all = true;
    host.play (0.5, 4, &all);
    CHECK (all && engine.isTransferArmed());
    host.stopped();
    CHECK (! engine.isTransferArmed());
    CHECK (settle (engine));
    const auto* t = onlyTrack (engine);
    CHECK (t != nullptr && engine.session().undoName() == "Transfer");
    if (t == nullptr) return;
    CHECK (t->audio != nullptr && std::int64_t (t->audio->numFrames()) == host.pos);
}

VM_TEST ("transfer: release() and prepare() during playback keep the take going, a new playback does not")
{
    Engine engine (hostedOptions());
    SimHost host (engine);
    engine.setTransferArmed (true);
    host.play (1.0, 3);

    // the host deactivates and activates the plugin (e.g. a block size change) and goes on playing
    engine.release();
    CHECK (! engine.isRecording() && ! engine.isTransferArmed());
    engine.prepare (rate, 2 * blockSize);
    bool all = true;
    host.play (1.0, 3, &all);
    CHECK (all && engine.isTransferArmed());

    // released at the end of a playback: the next playback (from the start) is not recorded
    engine.release();
    engine.prepare (rate, blockSize);
    CHECK (! engine.isTransferArmed());
    host.silence (100.0);
    const auto end = host.pos;
    host.pos = 0;
    bool any = false;
    host.play (0.5, 5, nullptr, &any);
    CHECK (! any && ! engine.isTransferArmed());
    host.stopped();
    CHECK (settle (engine));
    const auto* t = onlyTrack (engine);
    CHECK (t != nullptr && t->audio != nullptr && std::int64_t (t->audio->numFrames()) == end);
}

VM_TEST ("transfer: after a gap the take goes on only where continued playback would be")
{
    Engine engine (hostedOptions());
    SimHost host (engine);
    engine.setTransferArmed (true);
    host.play (1.0, 3);
    host.silence (2000.0);
    CHECK (! engine.isTransferArmed());

    // forward, but 10 s on after a 2 s gap: a new playback
    host.pos += (std::int64_t) std::llround (10.0 * rate);
    bool any = false;
    host.play (0.5, 4, nullptr, &any);
    CHECK (! any && ! engine.isTransferArmed());
    host.stopped();
    CHECK (settle (engine));
}

VM_TEST ("transfer: an offline bounce with the transfer armed renders the edits and records nothing (R1b-06)")
{
    Engine engine (hostedOptions());
    SimHost host (engine);
    engine.setTransferArmed (true);
    host.play (1.5, 3);
    host.stopped();
    CHECK (settle (engine));
    const auto* t = onlyTrack (engine);
    CHECK (t != nullptr && ! t->notes.empty());
    if (t == nullptr || t->notes.empty()) return;
    const auto id = t->id;
    const auto audioBefore = t->audio;
    const auto noteId = t->notes.front().id;
    const auto noteStart = t->notes.front().start, noteEnd = t->notes.front().end;
    const auto notesBefore = t->notes.size();
    engine.session().perform ("Pitch", [&] (Document& d) { d.findTrack (id)->findNote (noteId)->pitchShift = 2.0f; return RenderRanges(); });
    CHECK (settle (engine));

    // The user arms the transfer (or left it armed) and bounces offline over the transferred range.
    engine.setTransferArmed (true);
    const auto noticesBefore = engine.armedOfflineBounceBlocks();
    host.offline = true;
    host.pos = 0;
    bool any = false;
    const auto from = (std::int64_t) std::llround ((noteStart + 0.05) * rate);
    double worst = 0.0, editedEnergy = 0.0;
    int compared = 0;
    for (int k = 0; host.pos < (std::int64_t) std::llround (1.4 * rate); ++k)
    {
        const auto at = host.pos;
        const auto out = host.block (true, 3);
        any = any || engine.isRecording();
        if (k % 8 == 0) engine.update();
        if (at >= from && double (at + blockSize) / rate < noteEnd - 0.05)
        {
            std::vector<std::vector<float>> rendered;
            engine.readRenderedAudio (id, at, blockSize, rendered);
            for (int i = 0; i < blockSize; ++i)
            {
                worst = std::max (worst, double (std::abs (out[std::size_t (i)] - rendered[0][std::size_t (i)])));
                const double dry = signalAt (3, at + i);
                editedEnergy += (out[std::size_t (i)] - dry) * (out[std::size_t (i)] - dry);
            }
            ++compared;
        }
    }
    host.stopped();
    engine.update();
    // the bounce is the edited audio, not the dry input
    CHECK (! any);
    CHECK (compared > 3 && worst < 1.0e-5);
    CHECK (editedEnergy > 1.0);
    // nothing was recorded: no new pass, the edit and the undo history are untouched, and the transfer is still
    // armed for the next realtime playback (the user armed it)
    CHECK (settle (engine));
    CHECK (! engine.isAnalysing());
    CHECK (engine.session().undoName() == "Pitch");
    CHECK (engine.document().findTrack (id)->audio == audioBefore);
    CHECK (engine.document().findTrack (id)->notes.size() == notesBefore);
    CHECK (engine.document().findTrack (id)->findNote (noteId) != nullptr
           && engine.document().findTrack (id)->findNote (noteId)->pitchShift == 2.0f);
    CHECK (engine.isTransferArmed());
    // the UI is told, so it can say why nothing was recorded
    CHECK (engine.armedOfflineBounceBlocks() > noticesBefore);

    // realtime playback still records while armed (and is not counted)
    const auto noticesAfter = engine.armedOfflineBounceBlocks();
    host.offline = false;
    host.pos = 0;
    bool all = true;
    host.play (0.5, 3, &all);
    CHECK (all);
    CHECK (engine.armedOfflineBounceBlocks() == noticesAfter);
    host.stopped();
    CHECK (! engine.isTransferArmed());
    CHECK (settle (engine));
    CHECK (engine.session().undoName() == "Transfer");
}

VM_TEST ("transfer: a take ended by the watchdog does not go on in an offline bounce (R1b-06)")
{
    Engine engine (hostedOptions());
    SimHost host (engine);
    engine.setTransferArmed (true);
    host.play (1.0, 3);
    host.silence (1000.0);
    CHECK (! engine.isTransferArmed());

    // an offline bounce right where the take ended (the host is fast offline: forward is all it could check)
    host.offline = true;
    bool any = false;
    const auto notices = engine.armedOfflineBounceBlocks();
    host.play (0.5, 4, nullptr, &any);
    CHECK (! any && ! engine.isTransferArmed());
    CHECK (engine.armedOfflineBounceBlocks() == notices); // not armed: nothing to explain
    host.silence (1000.0);

    // and the take is not resumed by a realtime playback after the bounce either
    host.offline = false;
    host.play (0.5, 4, nullptr, &any);
    CHECK (! any && ! engine.isTransferArmed());
    host.stopped();
    CHECK (settle (engine));
    const auto* t = onlyTrack (engine);
    CHECK (t != nullptr && t->audio != nullptr && std::int64_t (t->audio->numFrames()) == (std::int64_t) (int (1.0 * rate / blockSize) * blockSize));
}

VM_TEST ("local play in a plugin needs a host that processes, and says so otherwise (R1-03)")
{
    Engine engine (hostedOptions());
    engine.prepare (rate, blockSize);
    engine.addTrack (makeAudio (2.0, rate, 1, 2), "one");
    CHECK (settle (engine));

    // the host has never called process(): playing would only freeze
    CHECK (! engine.isHostProcessing());
    engine.play();
    CHECK (! engine.isPlaying() && engine.localPlayRefusals() == 1);

    // a host that keeps processing while stopped: the own transport runs
    SimHost host (engine);
    host.stopped (2);
    CHECK (engine.isHostProcessing());
    engine.play();
    CHECK (engine.isPlaying());
    host.stopped (20);
    CHECK (engine.position() > 0.2);

    // the host stops processing: the own transport stops too and the UI is told
    host.silence (700.0);
    CHECK (! engine.isPlaying() && engine.localPlayRefusals() == 2);
    engine.play();
    CHECK (! engine.isPlaying() && engine.localPlayRefusals() == 3);
}

VM_TEST ("Play / Stop can run only while the host processes and is not playing, and the UI hears of changes")
{
    // the UI enables Play / Stop with canPlayLocally(); when it can't run, Space goes to the host's transport
    struct Counter : SessionListener
    {
        int changes = 0;
        void transportChanged() override { ++changes; }
    } counter;

    Engine engine (hostedOptions());
    engine.session().addListener (&counter);
    SimHost host (engine);
    engine.addTrack (makeAudio (2.0, rate, 1, 2), "one");
    CHECK (settle (engine));
    CHECK (! engine.isHostProcessing() && ! engine.canPlayLocally());

    // the host starts processing while stopped: the own transport can run, and the UI is told
    int before = counter.changes;
    host.stopped (2);
    engine.update();
    CHECK (engine.canPlayLocally() && counter.changes > before);

    // running: it can always be stopped, also once the host goes quiet (the watchdog then stops it)
    engine.play();
    CHECK (engine.isPlaying() && engine.canPlayLocally());
    before = counter.changes;
    host.silence (700.0);
    CHECK (! engine.isPlaying() && ! engine.canPlayLocally() && counter.changes > before);

    // the host plays: its transport is the one to stop, so the keys are the host's
    host.play (0.2, 1);
    engine.update();
    CHECK (engine.isHostPlaying() && ! engine.canPlayLocally());
    host.stopped (2);
    engine.update();
    CHECK (engine.canPlayLocally());
    engine.session().removeListener (&counter);

    // no host: always
    Engine standalone (manualOptions());
    CHECK (standalone.canPlayLocally());
}

VM_TEST ("transfer: the saved state has the edits made during a take, and a load drops passes of the old project (R1-17)")
{
    // With a message manager, saveState off the message thread uses the published copy, as in a real host.
    struct ScopedMessageManager
    {
        ScopedMessageManager() { juce::MessageManager::getInstance(); }
        ~ScopedMessageManager() { juce::MessageManager::deleteInstance(); }
    } messageManager;
    {
        Engine engine (hostedOptions());
        SimHost host (engine);
        engine.setTransferArmed (true);
        host.play (1.5, 3);
        host.stopped();
        CHECK (settle (engine));
        const auto* t = onlyTrack (engine);
        CHECK (t != nullptr && ! t->notes.empty());
        if (t == nullptr || t->notes.empty()) return;
        const auto id = t->id;
        const auto audioBefore = t->audio;
        const auto noteId = t->notes.front().id;

        // a second take is being recorded further on; meanwhile the user drags a note (the mouse-up has not
        // arrived yet) and the host saves its project from another thread
        engine.setTransferArmed (true);
        host.pos = (std::int64_t) std::llround (3.0 * rate);
        host.play (0.5, 4);
        CHECK (engine.isRecording());
        engine.session().beginGesture ("Drag");
        engine.session().updateGesture ([&] (Document& d) { d.findTrack (id)->findNote (noteId)->pitchShift = 3.0f; return RenderRanges(); });
        host.play (0.5, 4);
        juce::MemoryBlock saved;
        std::thread ([&] { engine.saveState (saved); }).join();
        {
            Engine other (hostedOptions());
            CHECK (other.loadState (saved.getData(), saved.getSize()).wasOk());
            const auto* n = other.document().findTrack (id) != nullptr ? other.document().findTrack (id)->findNote (noteId) : nullptr;
            CHECK (n != nullptr && n->pitchShift == 3.0f);
            other.cancelAllJobs();
        }
        engine.session().endGesture();

        // the host reloads that state while the take still records: the take's pass belongs to the old
        // project and must not be merged into the loaded one
        CHECK (engine.loadState (saved.getData(), saved.getSize()).wasOk());
        CHECK (! engine.isTransferArmed());
        bool any = false;
        host.play (0.3, 4, nullptr, &any);
        CHECK (! any);
        host.stopped();
        CHECK (settle (engine));
        t = onlyTrack (engine);
        CHECK (t != nullptr && t->audio != nullptr && t->audio->numFrames() == audioBefore->numFrames());
        CHECK (engine.document().findTrack (id) != nullptr && engine.document().findTrack (id)->findNote (noteId) != nullptr);
        if (const auto* tr = engine.document().findTrack (id))
            if (const auto* n = tr->findNote (noteId)) CHECK (n->pitchShift == 3.0f);

        // the same for a pass that had ended but was not merged yet when the load came
        engine.setTransferArmed (true);
        host.pos = (std::int64_t) std::llround (3.0 * rate);
        host.play (0.5, 4);
        host.stopped(); // the pass is complete and waits in the recorder's queue
        CHECK (engine.loadState (saved.getData(), saved.getSize()).wasOk());
        CHECK (settle (engine));
        t = onlyTrack (engine);
        CHECK (t != nullptr && t->audio != nullptr && t->audio->numFrames() == audioBefore->numFrames());
        CHECK (engine.session().trackExtra (id) == nullptr || engine.session().trackExtra (id)->material.size() == 1);
    }
}
