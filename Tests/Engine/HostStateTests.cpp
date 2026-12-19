// The plugin state as the host sees it: the host is told when the project changed (so it can mark its own
// project as modified, R1b-05), and the state it asks for is always the latest, also across release / prepare at
// another sample rate and right after it restored a state (R1b-02).
#include "EngineTestKit.h"
#include "Plugin/PluginProcessor.h"
#include <atomic>
#include <functional>
#include <thread>
#include <utility>

using namespace vm;
using namespace vmtest;

namespace
{
constexpr double rate = 44100.0;
constexpr int blockSize = 512;
constexpr double blockMs = 1000.0 * blockSize / rate;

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

/** With a message manager, saveState / loadState off the message thread take the paths a real host uses. */
struct ScopedMessageManager
{
    ScopedMessageManager() { juce::MessageManager::getInstance(); }
    ~ScopedMessageManager() { juce::MessageManager::deleteInstance(); }
    /** Runs the messages posted so far (once per message manager: it ends with a quit message). */
    static void runPosted()
    {
        juce::MessageManager::callAsync ([] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
        juce::MessageManager::getInstance()->runDispatchLoop();
    }
};

/** A host calling process() one block at a time, the fake clock moving in real time. */
struct SimHost
{
    explicit SimHost (Engine& e, double sampleRate = rate) : engine (e), buffer (2, blockSize), sr (sampleRate)
    {
        engine.prepare (sr, blockSize);
        engine.update();
    }
    void block (bool playing, int tag, double bpm = 120.0)
    {
        HostTransport h;
        h.playing = playing;
        h.hasTimeSamples = true;
        h.timeSamples = pos;
        h.timeSeconds = double (pos) / sr;
        h.bpm = bpm;
        for (int i = 0; i < blockSize; ++i)
        {
            buffer.setSample (0, i, signalAt (tag, pos + i));
            buffer.setSample (1, i, 0.5f * signalAt (tag, pos + i));
        }
        engine.process (buffer, &h, false);
        if (playing) pos += blockSize;
        advanceClock (1000.0 * blockSize / sr);
    }
    void play (double seconds, int tag)
    {
        const int blocks = int (seconds * sr / blockSize);
        for (int k = 0; k < blocks; ++k)
        {
            block (true, tag);
            if (k % 8 == 0) engine.update();
        }
    }
    /** The host stops calling process() (Logic past the end of a region): the watchdog ends the take. */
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
    double sr;
    std::int64_t pos = 0;
};

/** Lets the fake clock run with the message thread going (update() every 33 ms). */
void idle (Engine& engine, double ms)
{
    for (double t = 0.0; t < ms; t += 33.0)
    {
        advanceClock (33.0);
        engine.update();
    }
}

bool settleIdle (Engine& engine)
{
    const bool ok = settle (engine);
    idle (engine, 2100.0); // long enough for a pending report and the pause after it
    return ok;
}

Document loadedDocument (const juce::MemoryBlock& state)
{
    Engine other (manualOptions());
    if (other.loadState (state.getData(), state.getSize()).failed()) return {};
    other.cancelAllJobs();
    return other.document();
}

juce::MemoryBlock saveOffThread (Engine& engine)
{
    juce::MemoryBlock saved;
    std::thread ([&] { engine.saveState (saved); }).join();
    return saved;
}
} // namespace

VM_TEST ("the host is told when the project changed, debounced, and not for loads, saves or the host's tempo (R1b-05)")
{
    int told = 0;
    Engine engine (hostedOptions());
    engine.setHostStateChangedCallback ([&] { ++told; });
    engine.prepare (rate, blockSize);
    const auto id = engine.addTrack (makeAudio (2.0, rate, 1, 2), "one");
    CHECK (settleIdle (engine));
    CHECK (told >= 1); // a new track
    const auto* t = engine.document().findTrack (id);
    CHECK (t != nullptr && t->notes.size() >= 3);
    if (t == nullptr || t->notes.size() < 3) return;
    const auto a = t->notes[0].id, b = t->notes[1].id;

    // an edit: told at the next update
    told = 0;
    engine.session().perform ("Pitch", [&] (Document& d) { d.findTrack (id)->findNote (a)->pitchShift = 1.0f; return RenderRanges(); });
    engine.update();
    CHECK (told == 1);
    // edits in quick succession: once more, a second later, not once per edit
    for (int k = 0; k < 10; ++k)
    {
        engine.session().perform ("Level", [&] (Document& d) { d.findTrack (id)->findNote (a)->gainDb = -float (k + 1); return RenderRanges(); });
        idle (engine, 50.0);
    }
    CHECK (told == 1);
    idle (engine, 1000.0);
    CHECK (told == 2);

    // a drag: nothing while the mouse moves, once when it ends
    told = 0;
    engine.session().beginGesture ("Drag");
    for (int k = 0; k < 60; ++k)
    {
        engine.session().updateGesture ([&] (Document& d) { d.findTrack (id)->findNote (b)->pitchShift = 0.05f * float (k); return RenderRanges(); });
        idle (engine, 33.0);
    }
    CHECK (told == 0);
    engine.session().endGesture();
    engine.update();
    CHECK (told == 1);

    // a drag that rests (its mouse-up may never come, R1-17) is reported once it has rested for a second
    told = 0;
    idle (engine, 1100.0);
    engine.session().beginGesture ("Drag");
    engine.session().updateGesture ([&] (Document& d) { d.findTrack (id)->findNote (b)->pitchShift = -1.0f; return RenderRanges(); });
    idle (engine, 500.0);
    CHECK (told == 0);
    idle (engine, 600.0);
    CHECK (told == 1);
    engine.session().endGesture(); // no change since: nothing new to tell
    idle (engine, 1100.0);
    CHECK (told == 1);

    // undo is a change too
    told = 0;
    engine.session().undo();
    CHECK (settleIdle (engine));
    CHECK (told == 1);

    // the host asking for the state, or giving one back, is not a change; the host's tempo is the host's
    told = 0;
    juce::MemoryBlock state;
    engine.saveState (state);
    const auto offThread = saveOffThread (engine);
    CHECK (offThread.getSize() > 0);
    CHECK (engine.loadState (state.getData(), state.getSize()).wasOk());
    CHECK (settleIdle (engine));
    SimHost host (engine);
    host.block (false, 1, 97.0);
    idle (engine, 1100.0);
    CHECK (engine.document().tempo.tempos.front().bpm == 97.0);
    CHECK (told == 0);
    engine.newProject();
    idle (engine, 1100.0);
    CHECK (told == 0);
}

VM_TEST ("the host is told when a transfer pass is merged, not for a bypass, a dropped audition or a bypassed offline bounce")
{
    int told = 0;
    Engine engine (hostedOptions());
    engine.setHostStateChangedCallback ([&] { ++told; });
    SimHost host (engine);

    // a transfer: the merged pass (and its analysis) changes the project
    engine.setTransferArmed (true);
    host.play (1.5, 3);
    host.block (false, 3);
    CHECK (! engine.isTransferArmed());
    CHECK (settleIdle (engine));
    CHECK (engine.document().tracks.size() == 1);
    CHECK (engine.session().undoName() == "Transfer");
    CHECK (told >= 1);
    if (engine.document().tracks.empty()) return;
    const auto id = engine.document().tracks.front().id;

    told = 0;
    const auto bounces = engine.armedOfflineBounceBlocks();
    // bypassed in the middle of playback, then playing again
    host.pos = 0;
    host.play (0.5, 3);
    for (int k = 0; k < 40; ++k)
    {
        engine.processBypassed();
        advanceClock (blockMs);
    }
    engine.update();
    host.play (0.5, 3);
    host.block (false, 3);
    // an audition asked for while the host does not call, dropped when it calls again; one dropped by a bypass
    engine.auditionRange (id, 0.1, 0.6);
    host.silence (1000.0);
    host.pos = 0;
    host.play (0.3, 3);
    host.block (false, 3);
    engine.auditionRange (id, 0.1, 0.6);
    engine.processBypassed();
    host.block (false, 3);
    // an offline bounce with the transfer armed while the plugin is bypassed (the host calls only
    // processBlockBypassed, which has no nonRealtime): nothing recorded, nothing counted
    engine.setTransferArmed (true);
    for (int k = 0; k < 40; ++k)
    {
        engine.processBypassed();
        advanceClock (blockMs);
        if (k % 8 == 0) engine.update();
    }
    CHECK (! engine.isRecording());
    engine.setTransferArmed (false);
    CHECK (settleIdle (engine));

    CHECK (told == 0);
    CHECK (engine.armedOfflineBounceBlocks() == bounces);
    CHECK (engine.document().tracks.size() == 1);
    CHECK (engine.session().undoName() == "Transfer");
}

VM_TEST ("the processor reports project changes to the host as a non-parameter state change (R1b-05)")
{
    struct Listener : juce::AudioProcessorListener
    {
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
        {
            ++changes;
            stateFlag = stateFlag && d.nonParameterStateChanged && ! d.latencyChanged && ! d.programChanged;
        }
        int changes = 0;
        bool stateFlag = true;
    } listener;

    juce::MemoryBlock state;
    {
        VibeMeloProcessor p;
        p.addListener (&listener);
        p.prepareToPlay (rate, blockSize);
        auto& engine = p.engine();
        const auto id = engine.addTrack (makeAudio (2.0, rate, 1, 3), "one");
        CHECK (settle (engine));
        CHECK (listener.changes >= 1 && listener.stateFlag);
        p.getStateInformation (state);
        p.removeListener (&listener);
        (void) id;
    }
    {
        // a state the host gives back is not reported as a change, nor is the host asking for it
        listener.changes = 0;
        VibeMeloProcessor p;
        p.addListener (&listener);
        p.prepareToPlay (rate, blockSize);
        p.setStateInformation (state.getData(), int (state.getSize()));
        CHECK (settle (p.engine()));
        juce::MemoryBlock again;
        p.getStateInformation (again);
        p.engine().update();
        CHECK (listener.changes == 0);
        // an edit is (the real clock: the first report is not held back)
        const auto& t = p.engine().document().tracks.front();
        const auto id = t.id, note = t.notes.front().id;
        p.engine().session().perform ("Pitch", [&] (Document& d) { d.findTrack (id)->findNote (note)->pitchShift = 2.0f; return RenderRanges(); });
        p.engine().update();
        CHECK (listener.changes == 1 && listener.stateFlag);
        p.removeListener (&listener);
    }
}

VM_TEST ("release and prepare at another sample rate keep the latest state, with passes ended by the watchdog and an open drag (R1b-02)")
{
    const ScopedMessageManager messageManager;
    Engine engine (hostedOptions());
    SimHost host (engine);

    // a take that ends because the host stops calling (no "stopped" block), as in Logic
    engine.setTransferArmed (true);
    host.play (1.5, 3);
    host.silence (1000.0);
    CHECK (! engine.isRecording() && ! engine.isTransferArmed());
    CHECK (settle (engine));
    CHECK (engine.document().tracks.size() == 1);
    if (engine.document().tracks.size() != 1 || engine.document().tracks.front().notes.size() < 2) return;
    const auto id = engine.document().tracks.front().id;
    const auto a = engine.document().tracks.front().notes[0].id, b = engine.document().tracks.front().notes[1].id;

    // an edit, and a second take further on, again ended by the watchdog
    engine.session().perform ("Pitch", [&] (Document& d) { d.findTrack (id)->findNote (a)->pitchShift = 2.0f; return RenderRanges(); });
    engine.setTransferArmed (true);
    host.pos = (std::int64_t) std::llround (3.0 * rate);
    host.play (1.0, 4);
    host.silence (1000.0);
    CHECK (settle (engine));
    CHECK (engine.document().findTrack (id)->audio->duration() > 3.9);
    // and a drag whose mouse-up never came
    engine.session().beginGesture ("Drag");
    engine.session().updateGesture ([&] (Document& d) { d.findTrack (id)->findNote (b)->pitchShift = -3.0f; return RenderRanges(); });
    idle (engine, 300.0);

    // the host changes the sample rate: release, prepare at 48 kHz (the audio thread side), the message thread runs
    engine.release();
    engine.prepare (48000.0, blockSize);
    idle (engine, 300.0);
    CHECK (settle (engine));
    const auto expected = engine.document();
    CHECK (expected.findTrack (id)->findNote (a)->pitchShift == 2.0f);
    CHECK (expected.findTrack (id)->findNote (b)->pitchShift == -3.0f);

    // what the host gets, from any thread, is that document
    const auto offThread = saveOffThread (engine);
    juce::MemoryBlock onThread;
    engine.saveState (onThread);
    CHECK (sameDocuments (loadedDocument (offThread), expected));
    CHECK (sameDocuments (loadedDocument (onThread), expected));

    // the host re-creates the plugin (a new process) and restores that state from another thread; it may ask for
    // the state again before the message thread has applied it: it gets back what it gave, not an empty project
    Engine restored (hostedOptions());
    SimHost newHost (restored, 48000.0);
    juce::Result loaded = juce::Result::fail ("not run");
    std::thread ([&] { loaded = restored.loadState (offThread.getData(), offThread.getSize()); }).join();
    CHECK (loaded.wasOk());
    CHECK (restored.document().tracks.empty()); // not applied yet
    CHECK (sameDocuments (loadedDocument (saveOffThread (restored)), expected));
    juce::MemoryBlock beforeApply;
    restored.saveState (beforeApply); // on the message thread too
    CHECK (sameDocuments (loadedDocument (beforeApply), expected));
    // an edit made meanwhile on the message thread does not replace the state about to be loaded
    restored.addTrack (makeAudio (1.0, 48000.0, 1, 5), "meanwhile");
    restored.update();
    CHECK (sameDocuments (loadedDocument (saveOffThread (restored)), expected));

    ScopedMessageManager::runPosted();
    CHECK (sameDocuments (restored.document(), expected));
    CHECK (settle (restored));

    // and after another sample rate change the restored state is still what the host gets (it was republished)
    restored.release();
    restored.prepare (44100.0, blockSize);
    idle (restored, 300.0);
    CHECK (sameDocuments (loadedDocument (saveOffThread (restored)), expected));
    juce::MemoryBlock again;
    restored.saveState (again);
    CHECK (sameDocuments (loadedDocument (again), expected));
    restored.cancelAllJobs();
}

VM_TEST ("states the host gives in quick succession off the message thread: the last one given is the one kept (R1b-02)")
{
    const ScopedMessageManager messageManager;
    // three different projects, as the host would give them
    std::vector<juce::MemoryBlock> states;
    std::vector<Document> documents;
    for (int k = 0; k < 3; ++k)
    {
        Engine source (manualOptions());
        for (int t = 0; t <= k; ++t)
            source.addTrack (makeAudio (0.5 + 0.25 * k, rate, 1, 10 + 3 * k + t), "track " + juce::String (t));
        CHECK (settle (source));
        juce::MemoryBlock state;
        source.saveState (state);
        states.push_back (state);
        documents.push_back (source.document());
    }

    // Two loads before the message thread gets to either. Then, after the one that is applied has checked that it
    // is the latest and before it is applied, the host gives a third: that one must win, not be dropped.
    std::function<void()> whenChecked;
    int checkedLoads = 0;
    auto options = hostedOptions();
    options.deferredLoadCheckedHook = [&]
    {
        ++checkedLoads;
        if (whenChecked) std::exchange (whenChecked, nullptr)();
    };
    Engine engine (options);
    SimHost host (engine);
    const auto loadOffThread = [&] (const juce::MemoryBlock& state)
    {
        juce::Result loaded = juce::Result::fail ("not run");
        std::thread ([&] { loaded = engine.loadState (state.getData(), state.getSize()); }).join();
        CHECK (loaded.wasOk());
    };
    whenChecked = [&]
    {
        CHECK (engine.document().tracks.empty()); // the second load is not applied yet
        loadOffThread (states[2]);
        CHECK (sameDocuments (loadedDocument (saveOffThread (engine)), documents[2]));
        // the third load's apply was queued by now: stop after it
        juce::MessageManager::callAsync ([] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
    };
    loadOffThread (states[0]);
    loadOffThread (states[1]);
    CHECK (sameDocuments (loadedDocument (saveOffThread (engine)), documents[1]));
    juce::MessageManager::getInstance()->runDispatchLoop();

    CHECK (whenChecked == nullptr); // the second load was applied (the first one was skipped) ...
    CHECK (checkedLoads == 2);      // ... and then the third, given between the second one's check and its apply
    CHECK (sameDocuments (engine.document(), documents[2]));
    CHECK (settle (engine));
    CHECK (sameDocuments (loadedDocument (saveOffThread (engine)), documents[2]));
    juce::MemoryBlock onThread;
    engine.saveState (onThread);
    CHECK (sameDocuments (loadedDocument (onThread), documents[2]));
    engine.cancelAllJobs();
}
