// Tests of VibeMeloProcessor: playback, mix, cycle, audition, transfer through a simulated host, plugin state,
// and a check that the audio path does not allocate.
#include "EngineTestKit.h"
#include "Plugin/PluginProcessor.h"
#include <atomic>
#include <cstdlib>
#include <new>

using namespace vm;
using namespace vmtest;

// The test binary has no GUI; PluginEditorFactory.cpp is not part of it.
juce::AudioProcessorEditor* VibeMeloProcessor::createEditor() { return nullptr; }

// ---- allocation counting: every operator new / delete on a thread that has switched it on is counted ----
namespace
{
thread_local bool countAllocations = false;
std::atomic<int> allocationCount { 0 };
}
void* operator new (std::size_t size)
{
    if (countAllocations) allocationCount.fetch_add (1);
    if (void* p = std::malloc (size != 0 ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept
{
    if (countAllocations && p != nullptr) allocationCount.fetch_add (1);
    std::free (p);
}
void operator delete (void* p, std::size_t) noexcept
{
    if (countAllocations && p != nullptr) allocationCount.fetch_add (1);
    std::free (p);
}

namespace
{
constexpr double rate = 44100.0;
constexpr int blockSize = 512;

struct FakePlayHead : juce::AudioPlayHead
{
    juce::Optional<PositionInfo> getPosition() const override { return info; }
    PositionInfo info;
};

/** Processes one block; returns the output channels. input may be null (silence). */
std::vector<std::vector<float>> runBlock (VibeMeloProcessor& p, int channels = 2, const std::vector<std::vector<float>>* input = nullptr)
{
    juce::AudioBuffer<float> buffer (channels, blockSize);
    buffer.clear();
    if (input != nullptr)
        for (int c = 0; c < channels; ++c) buffer.copyFrom (c, 0, (*input)[std::size_t (c)].data(), blockSize);
    juce::MidiBuffer midi;
    p.processBlock (buffer, midi);
    std::vector<std::vector<float>> out;
    for (int c = 0; c < channels; ++c) out.emplace_back (buffer.getReadPointer (c), buffer.getReadPointer (c) + blockSize);
    return out;
}

std::vector<float> cached (Engine& e, TrackId id, std::int64_t start, int num, int channel)
{
    std::vector<std::vector<float>> out;
    e.readRenderedAudio (id, start, num, out);
    return out[std::min (std::size_t (channel), out.size() - 1)];
}

/** The simulated host: plays `blocks` blocks from `start` (samples) feeding the signal `tag`; returns the outputs. */
struct Host
{
    Host (VibeMeloProcessor& processor) : p (processor)
    {
        p.setPlayHead (&head);
        head.info.setBpm (97.0);
        head.info.setTimeSignature (juce::AudioPlayHead::TimeSignature { 3, 4 });
    }
    ~Host() { p.setPlayHead (nullptr); }

    std::vector<std::vector<float>> block (bool playing, std::int64_t pos, int tag)
    {
        head.info.setIsPlaying (playing);
        head.info.setTimeInSamples (pos);
        head.info.setTimeInSeconds (double (pos) / rate);
        std::vector<std::vector<float>> in (2, std::vector<float> (blockSize));
        for (int i = 0; i < blockSize; ++i)
        {
            in[0][std::size_t (i)] = signalAt (tag, pos + i);
            in[1][std::size_t (i)] = 0.5f * signalAt (tag, pos + i);
        }
        return runBlock (p, 2, &in);
    }
    void stop (std::int64_t pos)
    {
        for (int i = 0; i < 3; ++i) block (false, pos, 1);
    }
    VibeMeloProcessor& p;
    FakePlayHead head;
};
} // namespace

VM_TEST ("standalone playback produces the mix with gain, pan, mute and solo and advances the position")
{
    VibeMeloProcessor p;
    auto& engine = p.engine();
    p.prepareToPlay (rate, blockSize);
    const auto a = engine.addTrack (makeAudio (3.0, rate, 1, 3), "mono");
    const auto b = engine.addTrack (makeAudio (3.0, 48000.0, 2, 5), "stereo");
    CHECK (settle (engine));
    CHECK (! engine.isHosted());

    // stopped: silence
    CHECK (energy (runBlock (p)[0]) == 0.0);
    CHECK (engine.position() == 0.0);

    engine.session().perform ("Mix", [&] (Document& d)
    {
        d.findTrack (a)->gainDb = -6.0f;
        d.findTrack (b)->pan = -0.5f; // right side at half level
        return RenderRanges();
    });
    CHECK (engine.pendingRenderWork() == 0); // mix changes need no rendering
    const float ga = float (dbToGain (-6.0));

    engine.play();
    CHECK (engine.isPlaying());
    runBlock (p); // starts with a short fade in
    std::int64_t pos = blockSize;
    const auto expectMix = [&] (float gainA, float gainBLeft, float gainBRight, int blocks)
    {
        double worst = 0.0;
        for (int k = 0; k < blocks; ++k, pos += blockSize)
        {
            const auto out = runBlock (p);
            const auto ta = cached (engine, a, pos, blockSize, 0);
            const auto bl = cached (engine, b, pos, blockSize, 0), br = cached (engine, b, pos, blockSize, 1);
            for (std::size_t i = 0; i < std::size_t (blockSize); ++i)
            {
                worst = std::max (worst, double (std::abs (out[0][i] - (ta[i] * gainA + bl[i] * gainBLeft))));
                worst = std::max (worst, double (std::abs (out[1][i] - (ta[i] * gainA + br[i] * gainBRight))));
            }
        }
        return worst;
    };
    CHECK (expectMix (ga, 1.0f, 0.5f, 20) < 1.0e-6);
    CHECK_NEAR (engine.position(), double (pos) / rate, 1e-9);
    CHECK (engine.outputLevels().peakLeft > 0.05f);
    CHECK (engine.outputLevels().peakLeft == 0.0f); // reset by the read before

    // mute: after one block of gliding, the track is gone
    engine.session().perform ("Mute", [&] (Document& d) { d.findTrack (a)->mute = true; return RenderRanges(); });
    runBlock (p);
    pos += blockSize;
    CHECK (expectMix (0.0f, 1.0f, 0.5f, 5) < 1.0e-6);

    // solo wins over everything else
    engine.session().perform ("Solo", [&] (Document& d)
    {
        d.findTrack (a)->mute = false;
        d.findTrack (a)->solo = true;
        return RenderRanges();
    });
    runBlock (p);
    pos += blockSize;
    CHECK (expectMix (ga, 0.0f, 0.0f, 5) < 1.0e-6);
    engine.session().undo();
    engine.session().undo();
    runBlock (p);
    pos += blockSize;

    // master level
    engine.setMasterGainDb (-12.0f);
    runBlock (p);
    pos += blockSize;
    const float master = float (dbToGain (-12.0));
    CHECK (expectMix (ga * master, master, 0.5f * master, 3) < 1.0e-6);
    engine.setMasterGainDb (0.0f);
    runBlock (p);
    pos += blockSize;

    // mono bus: the average of left and right
    {
        const auto out = runBlock (p, 1);
        const auto ta = cached (engine, a, pos, blockSize, 0);
        const auto bl = cached (engine, b, pos, blockSize, 0), br = cached (engine, b, pos, blockSize, 1);
        double worst = 0.0;
        for (std::size_t i = 0; i < std::size_t (blockSize); ++i)
            worst = std::max (worst, double (std::abs (out[0][i] - 0.5f * (2.0f * ta[i] * ga + bl[i] + 0.5f * br[i]))));
        CHECK (worst < 1.0e-6);
        pos += blockSize;
    }

    // stop: a short fade, then silence, and the position stays
    engine.stop();
    runBlock (p);
    CHECK (energy (runBlock (p)[0]) == 0.0);
    CHECK_NEAR (engine.position(), double (pos) / rate, 1e-9);

    // locate, and playback stops by itself at the end of the document
    engine.locate (2.9);
    CHECK_NEAR (engine.position(), 2.9, 1e-12);
    engine.play();
    for (int i = 0; i < 20; ++i) runBlock (p);
    CHECK (! engine.isPlaying());
    CHECK_NEAR (engine.position(), 3.0, 1e-3);

    // bus layouts
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (juce::AudioChannelSet::mono());
    layout.outputBuses.add (juce::AudioChannelSet::mono());
    CHECK (p.isBusesLayoutSupported (layout));
    layout.inputBuses.getReference (0) = juce::AudioChannelSet::stereo();
    CHECK (! p.isBusesLayoutSupported (layout));
    layout.outputBuses.getReference (0) = juce::AudioChannelSet::stereo();
    CHECK (p.isBusesLayoutSupported (layout));
    layout.outputBuses.getReference (0) = juce::AudioChannelSet::create5point1();
    CHECK (! p.isBusesLayoutSupported (layout));
    p.releaseResources();
}

VM_TEST ("cycle loops the own transport")
{
    VibeMeloProcessor p;
    auto& engine = p.engine();
    p.prepareToPlay (rate, blockSize);
    const auto a = engine.addTrack (makeAudio (3.0, rate, 1, 3), "mono");
    CHECK (settle (engine));
    engine.setCycleRange (0.5, 1.0);
    engine.setCycleEnabled (true);
    engine.locate (0.9);
    engine.play();
    const auto cycleFrom = (std::int64_t) std::llround (0.5 * rate), cycleTo = (std::int64_t) std::llround (1.0 * rate);
    std::int64_t pos = (std::int64_t) std::llround (0.9 * rate);
    int wraps = 0;
    double worst = 0.0;
    for (int k = 0; k < 200; ++k)
    {
        const auto out = runBlock (p);
        for (int i = 0; i < blockSize; ++i)
        {
            if (k > 0) worst = std::max (worst, double (std::abs (out[0][std::size_t (i)] - cached (engine, a, pos, 1, 0)[0])));
            if (++pos >= cycleTo) { pos = cycleFrom; ++wraps; }
        }
        CHECK (engine.position() >= 0.5 - 1e-9 && engine.position() < 1.0);
    }
    CHECK (wraps >= 3);
    CHECK (worst < 1.0e-6);
    CHECK (engine.isPlaying());
    CHECK_NEAR (engine.position(), double (pos) / rate, 1e-9);
}

VM_TEST ("auditioning a note plays its rendered audio once")
{
    VibeMeloProcessor p;
    auto& engine = p.engine();
    p.prepareToPlay (rate, blockSize);
    const auto a = engine.addTrack (makeAudio (3.0, rate, 1, 3), "mono");
    CHECK (settle (engine));
    engine.session().perform ("Mute", [&] (Document& d) { d.findTrack (a)->mute = true; return RenderRanges(); });
    const auto note = engine.document().findTrack (a)->notes[1];
    engine.auditionNote (a, note.id);

    std::vector<float> heard;
    for (int k = 0; k < 120; ++k)
    {
        const auto out = runBlock (p);
        heard.insert (heard.end(), out[0].begin(), out[0].end());
    }
    const auto expected = cached (engine, a, (std::int64_t) std::llround (note.start * rate), int (std::llround (note.duration() * rate)), 0);
    CHECK (heard.size() > expected.size() + 2000);
    // identical in the middle (short fades at both ends), silent afterwards, transport untouched
    double worst = 0.0;
    for (std::size_t i = 1000; i + 1000 < expected.size(); ++i) worst = std::max (worst, double (std::abs (heard[i] - expected[i])));
    CHECK (worst < 1.0e-6);
    CHECK (std::abs (heard[0]) < std::abs (expected[0]) + 1.0e-6f);
    double tail = 0.0;
    for (std::size_t i = expected.size(); i < heard.size(); ++i) tail += std::abs (heard[i]);
    CHECK (tail == 0.0);
    CHECK (! engine.isPlaying() && engine.position() == 0.0);

    // again: restarts; stopAudition silences it
    engine.auditionNote (a, note.id);
    CHECK (energy (runBlock (p)[0]) > 0.0);
    engine.stopAudition();
    CHECK (energy (runBlock (p)[0]) == 0.0);
}

VM_TEST ("transfer records host playback into the active track, pass by pass")
{
    VibeMeloProcessor p;
    auto& engine = p.engine();
    p.prepareToPlay (rate, blockSize);
    Host host (p);
    const int passBlocks = 86;
    const std::int64_t passLength = passBlocks * blockSize;
    const auto playPass = [&] (std::int64_t start, int tag, bool expectPassThrough)
    {
        double worst = 0.0;
        for (int k = 0; k < passBlocks; ++k)
        {
            const auto pos = start + k * blockSize;
            const auto out = host.block (true, pos, tag);
            if (expectPassThrough)
                for (int i = 0; i < blockSize; ++i)
                    worst = std::max (worst, double (std::abs (out[0][std::size_t (i)] - signalAt (tag, pos + i))));
            if (k % 8 == 0) engine.update();
        }
        host.stop (start + passLength);
        return worst;
    };

    // not armed: nothing is recorded, the input passes through, the host's tempo is followed
    CHECK (playPass (0, 2, true) == 0.0);
    CHECK (settle (engine));
    CHECK (engine.isHosted());
    CHECK (engine.document().tracks.empty());
    CHECK_NEAR (engine.document().tempo.tempos.front().bpm, 97.0, 1e-12);
    CHECK (engine.document().tempo.signatures.front().numerator == 3);
    CHECK (! engine.session().canUndo() && ! engine.isDirty()); // following the host is not an edit

    // pass 1 at 1.0 s
    engine.setTransferArmed (true);
    const std::int64_t start1 = 44100;
    host.block (true, start1, 11);
    CHECK (engine.isRecording() && engine.isHostPlaying());
    host.stop (start1 + blockSize); // a pass of one block is too short to be meant ...
    CHECK (settle (engine));
    CHECK (engine.document().tracks.empty()); // ... and is dropped
    CHECK (! engine.isTransferArmed());       // the take is over all the same
    engine.setTransferArmed (true);
    CHECK (playPass (start1, 11, true) == 0.0);   // while recording the input is heard
    CHECK (! engine.isTransferArmed());
    CHECK (! engine.isRecording());
    CHECK (pumpUntil (engine, [&] { return engine.isAnalysing(); }, 2000));
    CHECK (settle (engine));

    CHECK (engine.document().tracks.size() == 1);
    if (engine.document().tracks.size() != 1) return;
    const auto id = engine.document().tracks[0].id;
    const auto track = [&] () -> const Track& { return *engine.document().findTrack (id); };
    CHECK (engine.session().activeTrackId() == id);
    CHECK (engine.session().undoName() == "Transfer");
    CHECK_NEAR (track().offset, 1.0, 1e-12);
    CHECK (track().audio != nullptr && track().pitch != nullptr && ! track().notes.empty());
    CHECK (std::int64_t (track().audio->numFrames()) == passLength && track().audio->numChannels() == 2);
    const auto matches = [&] (std::int64_t at, std::int64_t num, int tag, std::int64_t timelineStart)
    {
        const auto& audio = *track().audio;
        for (std::int64_t i = 0; i < num; ++i)
            if (audio.channels[0][std::size_t (at + i)] != signalAt (tag, timelineStart + i)
                || audio.channels[1][std::size_t (at + i)] != 0.5f * signalAt (tag, timelineStart + i))
                return false;
        return true;
    };
    CHECK (matches (0, passLength, 11, start1));
    CHECK_NEAR (track().notes.front().start, 1.0, 1e-9);

    // an edit on the first pass must survive the next passes
    const auto editedId = track().notes.front().id;
    engine.session().perform ("Edit", [&] (Document& d) { d.findTrack (id)->findNote (editedId)->pitchShift = 2.0f; return RenderRanges(); });

    // pass 2 at 3.0 s extends the same track; the gap stays empty
    const std::int64_t start2 = 3 * 44100;
    engine.setTransferArmed (true);
    playPass (start2, 12, true);
    CHECK (settle (engine));
    CHECK (engine.document().tracks.size() == 1);
    CHECK_NEAR (track().offset, 1.0, 1e-12);
    CHECK (std::int64_t (track().audio->numFrames()) == (start2 - start1) + passLength);
    CHECK (matches (0, passLength, 11, start1));
    CHECK (matches (start2 - start1, passLength, 12, start2));
    CHECK (track().audio->channels[0][std::size_t (passLength + 100)] == 0.0f);
    CHECK (track().findNote (editedId) != nullptr && track().findNote (editedId)->pitchShift == 2.0f);
    const auto* extra = engine.session().trackExtra (id);
    CHECK (extra != nullptr && extra->material.size() == 2);

    // pass 3 at 0.5 s: starts before the track and overlaps pass 1, which it replaces there
    const std::int64_t start3 = 22050;
    engine.setTransferArmed (true);
    playPass (start3, 13, true);
    CHECK (settle (engine));
    CHECK_NEAR (track().offset, 0.5, 1e-12);
    CHECK (std::int64_t (track().audio->numFrames()) == (start2 - start3) + passLength);
    CHECK (matches (0, passLength, 13, start3));
    CHECK (matches (passLength, (start1 + passLength) - (start3 + passLength), 11, start3 + passLength)); // rest of pass 1
    CHECK (matches (start2 - start3, passLength, 12, start2));
    CHECK (track().findNote (editedId) == nullptr); // its audio was recorded over
    extra = engine.session().trackExtra (id);
    CHECK (extra != nullptr && extra->material.size() == 2);
    if (extra != nullptr && extra->material.size() == 2)
    {
        CHECK_NEAR (extra->material[0].start, 0.0, 1e-9);
        CHECK_NEAR (extra->material[0].end, double (start1 + passLength - start3) / rate, 1e-9);
        CHECK_NEAR (extra->material[1].start, double (start2 - start3) / rate, 1e-9);
    }
    // notes are sorted, do not overlap and lie inside the audio
    for (std::size_t i = 0; i < track().notes.size(); ++i)
    {
        const auto& n = track().notes[i];
        CHECK (n.srcStart >= 0.0 && n.srcEnd <= track().audio->duration() + 1e-9 && n.end > n.start);
        if (i > 0) CHECK (n.start >= track().notes[i - 1].end - 1e-9);
    }

    // not armed: the host hears the edited audio where material exists and its input elsewhere. The host plays
    // other audio than was transferred (14), so that the output shows exactly where the input is replaced; that
    // needs the match check off (with it, other audio passes through, see RegionSyncTests).
    engine.setTransferArmed (false);
    engine.setHostMatchCheck (false);
    const std::int64_t covered[2][2] = { { start3, start1 + passLength }, { start2, start2 + passLength } };
    const std::int64_t margin = 662; // around the borders the two are crossfaded (8 ms inside the material, over 5 ms)
    double worstInside = 0.0, worstOutside = 0.0;
    int inside = 0, outside = 0;
    const std::int64_t from = 4410;
    for (int k = 0; k < 400; ++k)
    {
        const auto pos = from + k * blockSize;
        const auto out = host.block (true, pos, 14);
        const auto rendered = cached (engine, id, pos, blockSize, 0);
        for (int i = 0; i < blockSize; ++i)
        {
            const auto t = pos + i;
            bool in = false, nearBorder = false;
            for (const auto& c : covered)
            {
                if (t >= c[0] + margin && t < c[1] - margin) in = true;
                if (std::abs (t - c[0]) <= margin || std::abs (t - c[1]) <= margin) nearBorder = true;
            }
            if (nearBorder) continue;
            if (in) { worstInside = std::max (worstInside, double (std::abs (out[0][std::size_t (i)] - rendered[std::size_t (i)]))); ++inside; }
            else { worstOutside = std::max (worstOutside, double (std::abs (out[0][std::size_t (i)] - signalAt (14, t)))); ++outside; }
        }
    }
    host.stop (from + 400 * blockSize);
    engine.setHostMatchCheck (true);
    CHECK (inside > 100000 && outside > 50000);
    CHECK (worstInside < 1.0e-6);
    CHECK (worstOutside < 1.0e-6);
    CHECK (engine.document().tracks.size() == 1 && ! engine.isAnalysing()); // nothing was recorded

    // host stopped: the input passes through, and the editor can play from its own transport
    engine.locate (1.2);
    engine.play();
    host.block (false, 0, 15);
    const auto local = host.block (false, 0, 15);
    const auto expected = cached (engine, id, (std::int64_t) std::llround (1.2 * rate) + blockSize, blockSize, 0);
    CHECK (maxDifference (local[0], expected) < 1.0e-6);
    CHECK (engine.isPlaying() && engine.position() > 1.2);
    host.block (true, 0, 15); // the host starts: its transport takes over
    CHECK (! engine.isPlaying());
    host.stop (blockSize);

    // each pass is one undo step
    engine.session().undo();
    CHECK_NEAR (track().offset, 1.0, 1e-12);
    CHECK (std::int64_t (track().audio->numFrames()) == (start2 - start1) + passLength);
    CHECK (track().findNote (editedId) != nullptr);
    CHECK (settle (engine));
    p.releaseResources();
}

VM_TEST ("a note moved from a transfer pass into the gap before it fades in at the material edge")
{
    VibeMeloProcessor p;
    auto& engine = p.engine();
    p.prepareToPlay (rate, blockSize);
    Host host (p);
    const int passBlocks = 86;
    const std::int64_t passLength = passBlocks * blockSize;
    const auto playPass = [&] (std::int64_t start, int tag)
    {
        for (int k = 0; k < passBlocks; ++k)
        {
            host.block (true, start + k * blockSize, tag);
            if (k % 8 == 0) engine.update();
        }
        host.stop (start + passLength);
    };

    // two passes, at 1.0 s and at 3.0 s: the audio between them is a zero-filled gap, not material
    engine.setTransferArmed (true);
    const std::int64_t start1 = 44100;
    std::int64_t start2 = 3 * 44100;
    while (std::abs (signalAt (12, start2)) < 0.3f) ++start2; // in the middle of a waveform, near its peak
    playPass (start1, 11);
    CHECK (settle (engine));
    engine.setTransferArmed (true); // a take disarms when the host stops (R1-02)
    playPass (start2, 12);
    CHECK (settle (engine));
    CHECK (! engine.isTransferArmed());
    CHECK (engine.document().tracks.size() == 1);
    if (engine.document().tracks.size() != 1) return;
    const auto id = engine.document().tracks[0].id;
    const auto* extra = engine.session().trackExtra (id);
    CHECK (extra != nullptr && extra->material.size() == 2);
    if (extra == nullptr || extra->material.size() != 2) return;
    const auto second = extra->material[1];
    const auto& audio = *engine.document().findTrack (id)->audio;
    const auto frames = int (audio.numFrames());

    // unedited: what is played is what was recorded, bit for bit
    const auto trackStart = (std::int64_t) std::llround (engine.document().findTrack (id)->offset * rate);
    CHECK (cached (engine, id, trackStart, frames, 0) == audio.channels[0]);

    // the second pass starts in the middle of a waveform; its first 0.4 s become a note moved 0.6 s earlier
    Note moved;
    engine.session().perform ("Move", [&] (Document& d)
    {
        auto& t = *d.findTrack (id);
        moved.id = d.newId();
        moved.kind = NoteKind::Pitched;
        moved.detectedPitch = 60.0f;
        moved.srcStart = second.start;
        moved.srcEnd = second.start + 0.4;
        moved.start = t.offset + second.start - 0.6;
        moved.end = moved.start + 0.4;
        t.notes = { moved };
        return RenderRanges().addTrack (id);
    });
    CHECK (settle (engine));
    const auto d0 = (std::int64_t) std::llround (moved.start * rate);
    const auto edge = cached (engine, id, d0 - 1000, 3000, 0);
    const auto unaware = renderDirect (*engine.document().findTrack (id), rate, d0 - 1000, 3000)[0]; // without material
    std::printf ("    first sample of the moved note %.4f (without material %.4f), source there %.4f\n", edge[1000],
                 unaware[1000], audio.channels[0][std::size_t (std::llround (second.start * rate))]);
    CHECK (std::abs (unaware[1000]) > 0.05); // without the material it would start at half its level
    CHECK (std::abs (edge[1000]) < 0.005);
    double jump = 0.0;
    for (std::size_t i = 1; i < edge.size(); ++i) jump = std::max (jump, double (std::abs (edge[i] - edge[i - 1])));
    CHECK (jump < 0.1);
    CHECK (energy (std::vector<float> (edge.begin(), edge.begin() + 1000)) == 0.0); // silence before it

    // export renders the same
    std::vector<std::vector<float>> exported;
    CHECK (renderOffline (engine.document(), id, rate, double (d0 - 1000) / rate, double (d0 + 2000) / rate, exported, {}, nullptr,
                          &engine.session().state().extras).wasOk());
    CHECK (! exported.empty() && maxDifference (exported[0], edge) == 0.0);

    // the material alone decides a re-render: without it the note starts at the source's level again
    engine.session().performOnState ("Material", [&] (ProjectState& st)
    {
        st.extras[id].material.clear();
        return RenderRanges();
    });
    CHECK (settle (engine));
    CHECK (maxDifference (cached (engine, id, d0 - 1000, 3000, 0), unaware) == 0.0);
    p.releaseResources();
}

VM_TEST ("plugin state round trip gives the same document and the same audio")
{
    juce::MemoryBlock state;
    Document original;
    std::vector<std::vector<float>> played;
    const auto playSome = [] (VibeMeloProcessor& p)
    {
        std::vector<std::vector<float>> all (2);
        p.engine().locate (0.25);
        p.engine().play();
        for (int k = 0; k < 60; ++k)
        {
            const auto out = runBlock (p);
            all[0].insert (all[0].end(), out[0].begin(), out[0].end());
            all[1].insert (all[1].end(), out[1].begin(), out[1].end());
        }
        p.engine().stop();
        return all;
    };
    {
        VibeMeloProcessor p;
        auto& engine = p.engine();
        p.prepareToPlay (rate, blockSize);
        const auto a = engine.addTrack (makeAudio (2.0, rate, 1, 3), "one");
        const auto b = engine.addTrack (makeAudio (2.5, 48000.0, 2, 5), "two", 0.25);
        CHECK (settle (engine));
        engine.session().perform ("Edit", [&] (Document& d)
        {
            auto* t = d.findTrack (a);
            t->gainDb = -3.0f;
            t->notes[0].pitchShift = 1.0f;
            t->notes[1].gainDb = -2.0f;
            d.findTrack (b)->pan = 0.3f;
            return RenderRanges();
        });
        engine.session().selectAll (a);
        engine.setMasterGainDb (-1.5f);
        CHECK (settle (engine));
        p.getStateInformation (state);
        CHECK (state.getSize() > 1000);
        CHECK (looksLikeProject (state.getData(), state.getSize()));
        juce::MemoryBlock again;
        p.getStateInformation (again);
        CHECK (again == state); // saving twice gives the same bytes (and reuses the compressed audio)
        original = engine.document();
        played = playSome (p);
        CHECK (energy (played[0]) > 0.0);
    }
    {
        VibeMeloProcessor p;
        auto& engine = p.engine();
        p.prepareToPlay (rate, blockSize);
        p.setStateInformation (state.getData(), int (state.getSize()));
        CHECK (! engine.isAnalysing());
        CHECK (settle (engine));
        CHECK (sameDocuments (engine.document(), original));
        CHECK (engine.session().selection().size() == original.tracks[0].notes.size());
        CHECK_NEAR (engine.masterGainDb(), -1.5, 1e-6);
        const auto again = playSome (p);
        CHECK (maxDifference (again[0], played[0]) == 0.0);
        CHECK (maxDifference (again[1], played[1]) == 0.0);

        // garbage is ignored
        const char junk[] = "definitely not a project";
        p.setStateInformation (junk, int (sizeof (junk)));
        CHECK (sameDocuments (engine.document(), original));
    }
}

VM_TEST ("the audio path does not allocate, also while the document is edited from another thread")
{
    VibeMeloProcessor p;
    auto& engine = p.engine();
    p.prepareToPlay (rate, blockSize);
    const auto a = engine.addTrack (makeAudio (4.0, rate, 2, 3), "one");
    const auto b = engine.addTrack (makeAudio (4.0, rate, 1, 5), "two");
    CHECK (settle (engine));
    engine.setCycleRange (0.2, 3.5);
    engine.setCycleEnabled (true);
    engine.play();

    // The "message thread" of this test: edits notes and mix, auditions, undoes, and runs update(), so that
    // mix snapshots, cache blocks and audition requests are replaced and retired all the time.
    std::atomic<bool> finished { false };
    std::thread editor ([&]
    {
        auto& session = engine.session();
        for (int k = 0; k < 400; ++k)
        {
            const auto& notes = session.document().findTrack (a)->notes;
            const auto id = notes[std::size_t (k) % notes.size()].id;
            if (k % 5 == 0)
                session.perform ("Gain", [&] (Document& d) { d.findTrack (b)->gainDb = float (-(k % 7)); return RenderRanges(); });
            else if (k % 5 == 1)
                session.perform ("Offset", [&] (Document& d)
                {
                    auto* t = d.findTrack (b);
                    const double by = (k % 2 == 0) ? 0.01 : -0.01;
                    t->offset += by;
                    for (auto& n : t->notes) { n.start += by; n.end += by; }
                    return RenderRanges();
                });
            else if (k % 5 == 2)
                engine.auditionNote (a, id);
            else if (k % 5 == 3 && session.canUndo() && k % 20 == 3)
                session.undo();
            else
                session.perform ("Pitch", [&] (Document& d) { d.findTrack (a)->findNote (id)->pitchShift = float (k % 12); return RenderRanges(); });
            engine.update();
            std::this_thread::sleep_for (std::chrono::microseconds (300));
        }
        finished.store (true);
    });

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    int blocks = 0;
    bool finite = true;
    while (! finished.load())
    {
        buffer.clear();
        countAllocations = true;
        p.processBlock (buffer, midi);
        countAllocations = false;
        ++blocks;
        for (int i = 0; i < blockSize; ++i) finite = finite && std::isfinite (buffer.getSample (0, i));
    }
    editor.join();
    CHECK (blocks > 100);
    CHECK (finite);
    CHECK (allocationCount.load() == 0);

    // the same for the plugin path with an armed transfer (recording into preallocated chunks)
    engine.stop();
    CHECK (settle (engine));
    Host host (p);
    engine.setTransferArmed (true);
    host.block (true, 0, 4); // also lets update() stock the recorder
    engine.update();
    std::atomic<bool> stopUpdating { false };
    std::thread updater ([&]
    {
        while (! stopUpdating.load())
        {
            engine.update();
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
    });
    std::vector<float> in (std::size_t (blockSize), 0.1f);
    for (int k = 1; k < 1200; ++k) // about 14 s: several recorder chunks
    {
        host.head.info.setIsPlaying (true);
        host.head.info.setTimeInSamples (std::int64_t (k) * blockSize);
        buffer.copyFrom (0, 0, in.data(), blockSize);
        buffer.copyFrom (1, 0, in.data(), blockSize);
        countAllocations = true;
        p.processBlock (buffer, midi);
        countAllocations = false;
    }
    host.head.info.setIsPlaying (false);
    countAllocations = true;
    p.processBlock (buffer, midi);
    countAllocations = false;
    stopUpdating.store (true);
    updater.join();
    CHECK (allocationCount.load() == 0);
    CHECK (! engine.isRecording());
    CHECK (settle (engine));
    const auto* t = engine.document().findTrack (engine.session().activeTrackId());
    CHECK (t != nullptr && t->audio != nullptr);

    // and for playback over the transfer with the host match check: the same input, then other input
    const auto mismatches = engine.hostMismatch().serial;
    std::vector<float> other ((std::size_t) blockSize);
    for (int k = 1; k < 400; ++k)
    {
        host.head.info.setIsPlaying (true);
        host.head.info.setTimeInSamples (std::int64_t (k) * blockSize);
        for (int i = 0; i < blockSize; ++i) other[std::size_t (i)] = 0.3f * std::sin (0.05f * float (k * blockSize + i));
        const auto& input = k < 200 ? in : other;
        buffer.copyFrom (0, 0, input.data(), blockSize);
        buffer.copyFrom (1, 0, input.data(), blockSize);
        countAllocations = true;
        p.processBlock (buffer, midi);
        countAllocations = false;
    }
    host.head.info.setIsPlaying (false);
    p.processBlock (buffer, midi);
    CHECK (allocationCount.load() == 0);
    CHECK (engine.hostMismatch().serial == mismatches + 1);
    p.releaseResources();
}

VM_TEST ("the host's tempo is followed while the host is stopped")
{
    VibeMeloProcessor p;
    auto& engine = p.engine();
    p.prepareToPlay (rate, blockSize);
    Host host (p);
    host.block (false, 0, 1);
    engine.update();
    CHECK (engine.isHosted() && ! engine.isHostPlaying());
    CHECK_NEAR (engine.document().tempo.tempos.front().bpm, 97.0, 1e-12);
    // a tempo change while stopped shows with the next block, without playing
    host.head.info.setBpm (90.0);
    host.head.info.setTimeSignature (juce::AudioPlayHead::TimeSignature { 6, 8 });
    host.block (false, 0, 1);
    engine.update();
    CHECK_NEAR (engine.document().tempo.tempos.front().bpm, 90.0, 1e-12);
    CHECK (engine.document().tempo.signatures.front().numerator == 6 && engine.document().tempo.signatures.front().denominator == 8);
    CHECK (! engine.session().canUndo() && ! engine.isDirty());
}

VM_TEST ("the processor knows when the host gives it a mono layout, also when the host changes it later (R1b-07)")
{
    VibeMeloProcessor p;
    CHECK (! p.hasMonoOutput()); // stereo by default
    const auto layout = [] (const juce::AudioChannelSet& set)
    {
        juce::AudioProcessor::BusesLayout l;
        l.inputBuses.add (set);
        l.outputBuses.add (set);
        return l;
    };
    // what an AU host does in Initialize: a mono insert (or one instance of a dual-mono insert) ...
    CHECK (p.setBusesLayout (layout (juce::AudioChannelSet::mono())));
    CHECK (p.hasMonoOutput());
    // ... and the track turned stereo while the instance (and its editor) stays
    CHECK (p.setBusesLayout (layout (juce::AudioChannelSet::stereo())));
    CHECK (! p.hasMonoOutput());
    // a layout the processor refuses changes nothing
    juce::AudioProcessor::BusesLayout monoToStereo;
    monoToStereo.inputBuses.add (juce::AudioChannelSet::mono());
    monoToStereo.outputBuses.add (juce::AudioChannelSet::stereo());
    CHECK (! p.setBusesLayout (monoToStereo));
    CHECK (! p.hasMonoOutput());
}

// ---- telling the host about changes (R1b-05, R3-01, R3-02) ----
namespace
{
/** A processor as the given plugin wrapper creates it. */
std::unique_ptr<VibeMeloProcessor> makeProcessor (juce::AudioProcessor::WrapperType type)
{
    juce::AudioProcessor::setTypeOfNextNewPlugin (type);
    auto p = std::make_unique<VibeMeloProcessor>();
    juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);
    return p;
}

/** What the plugin wrapper hears from the processor. */
struct WrapperSpy : juce::AudioProcessorListener
{
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float v) override
    {
        ++changes;
        values.push_back (v);
        CHECK (gestureOpen || hostWrites); // the processor's own changes: like a touch of a control
    }
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int) override { CHECK (! gestureOpen); gestureOpen = true; }
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int) override { CHECK (gestureOpen); gestureOpen = false; ++gestures; }
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
    {
        ++displayUpdates;
        nonParameterState = nonParameterState || d.nonParameterStateChanged;
        parameterInfo = parameterInfo || d.parameterInfoChanged;
    }
    int changes = 0, gestures = 0, displayUpdates = 0;
    bool gestureOpen = false, nonParameterState = false, parameterInfo = false;
    std::atomic<bool> hostWrites { false }; // the test plays the host writing the parameter
    std::vector<float> values;
};

/** Lets the engine's host notification throttle (about a second, real clock) run out, then updates. */
void pastThrottle (Engine& engine)
{
    std::this_thread::sleep_for (std::chrono::milliseconds (1100));
    engine.update();
}
} // namespace

VM_TEST ("the AU tells the host about edits with its hidden edit revision parameter, not for loads, the host's tempo or host writes (R3-01)")
{
    // only the AU has the parameter
    CHECK (makeProcessor (juce::AudioProcessor::wrapperType_VST3)->getParameters().isEmpty());
    CHECK (makeProcessor (juce::AudioProcessor::wrapperType_Standalone)->getParameters().isEmpty());

    auto processor = makeProcessor (juce::AudioProcessor::wrapperType_AudioUnit);
    auto& p = *processor;
    auto& engine = p.engine();
    auto* param = p.stateRevisionParameter();
    CHECK (param != nullptr && p.getParameters().size() == 1 && p.getParameters()[0] == param);
    if (param == nullptr) return;
    CHECK (! param->isAutomatable() && ! param->isMetaParameter()); // the AU wrapper flags it NonRealTime
    CHECK (dynamic_cast<juce::HostedAudioProcessorParameter*> (param) != nullptr
           && dynamic_cast<juce::HostedAudioProcessorParameter*> (param)->getVersionHint() == 1);
    CHECK (param->getName (100).contains ("internal"));
    WrapperSpy spy;
    p.addListener (&spy);
    p.prepareToPlay (rate, blockSize);

    // a new track: told at once
    const auto id = engine.addTrack (makeAudio (2.0, rate, 1, 3), "one");
    CHECK (settle (engine));
    CHECK (spy.changes >= 1);
    CHECK (spy.gestures == spy.changes && ! spy.gestureOpen);
    CHECK (spy.displayUpdates == 0); // no ClassInfo / ParameterList posts any more
    const auto* t = engine.document().findTrack (id);
    CHECK (t != nullptr && t->notes.size() >= 2);
    if (t == nullptr || t->notes.size() < 2) return;
    const auto a = t->notes[0].id;

    // nothing new: nothing to tell
    pastThrottle (engine);
    int told = spy.changes;
    pastThrottle (engine);
    CHECK (spy.changes == told);

    // an edit: a new value
    const float before = param->getValue();
    engine.session().perform ("Pitch", [&] (Document& d) { d.findTrack (id)->findNote (a)->pitchShift = 1.0f; return RenderRanges(); });
    engine.update();
    CHECK (spy.changes == told + 1);
    CHECK (param->getValue() != before && spy.values.back() == param->getValue());

    // a drag: nothing while it moves, once when it ends
    pastThrottle (engine);
    told = spy.changes;
    engine.session().beginGesture ("Drag");
    for (int k = 0; k < 10; ++k)
    {
        engine.session().updateGesture ([&] (Document& d) { d.findTrack (id)->findNote (a)->pitchShift = 0.1f * float (k); return RenderRanges(); });
        engine.update();
        std::this_thread::sleep_for (std::chrono::milliseconds (20));
    }
    CHECK (spy.changes == told);
    engine.session().endGesture();
    engine.update();
    CHECK (spy.changes == told + 1);

    // loading a state is not news for the host
    juce::MemoryBlock state;
    p.getStateInformation (state);
    pastThrottle (engine);
    told = spy.changes;
    p.setStateInformation (state.getData(), int (state.getSize()));
    CHECK (settle (engine));
    pastThrottle (engine);
    CHECK (spy.changes == told);

    // nor is the host's tempo that the engine follows
    {
        Host host (p);
        host.block (false, 0, 1);
        engine.update();
        CHECK_NEAR (engine.document().tempo.tempos.front().bpm, 97.0, 1e-12);
        pastThrottle (engine);
        CHECK (spy.changes == told);
    }

    // the host writing the parameter (automation, a preset, its undo, its controls view; from any thread) changes
    // nothing: not the project, not its undo history, and it is no edit to tell the host of
    const auto document = engine.document();
    const auto undoName = engine.session().undoName();
    const bool dirty = engine.isDirty();
    juce::MemoryBlock beforeWrites;
    p.getStateInformation (beforeWrites);
    const float next = param->getValue() + 1.0f / 1024.0f; // the value of the next bump
    spy.hostWrites = true;
    std::thread ([&] { param->setValueNotifyingHost (0.25f); }).join();
    param->setValueNotifyingHost (next);
    spy.hostWrites = false;
    told = spy.changes;
    pastThrottle (engine);
    CHECK (spy.changes == told);
    CHECK (sameDocuments (engine.document(), document));
    CHECK (engine.session().undoName() == undoName && engine.isDirty() == dirty);
    juce::MemoryBlock after;
    p.getStateInformation (after);
    CHECK (after == beforeWrites);

    // the next edit is told with a value the host does not have already
    engine.session().perform ("Pitch", [&] (Document& d) { d.findTrack (id)->findNote (a)->pitchShift = -1.0f; return RenderRanges(); });
    engine.update();
    CHECK (spy.changes == told + 1);
    CHECK (param->getValue() != next);
    CHECK (spy.displayUpdates == 0);
    p.removeListener (&spy);
}

VM_TEST ("the AU's edit revision: a bypass that ends a pass is no edit by itself, the pass merged into the track is (R3-01, R3-03)")
{
    auto processor = makeProcessor (juce::AudioProcessor::wrapperType_AudioUnit);
    auto& p = *processor;
    auto& engine = p.engine();
    auto* param = p.stateRevisionParameter();
    CHECK (param != nullptr);
    if (param == nullptr) return;
    WrapperSpy spy;
    p.addListener (&spy);
    p.prepareToPlay (rate, blockSize);
    Host host (p);
    const auto bypassBlocks = [&] (int n)
    {
        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        for (int k = 0; k < n; ++k)
        {
            buffer.clear();
            p.processBlockBypassed (buffer, midi);
        }
    };
    const auto play = [&] (std::int64_t start, int blocks, int tag)
    {
        for (int k = 0; k < blocks; ++k) host.block (true, start + k * blockSize, tag);
    };

    // the host plays and bypasses, nothing armed: nothing to tell
    play (0, 20, 2);
    bypassBlocks (4);
    pastThrottle (engine);
    CHECK (settle (engine));
    pastThrottle (engine);
    CHECK (spy.changes == 0);
    CHECK (engine.document().tracks.empty());

    // a pass the bypass ends: the bypass itself tells the host nothing (it runs on the audio thread) ...
    engine.setTransferArmed (true);
    play (44100, 86, 11);
    CHECK (engine.isRecording());
    const int told = spy.changes;
    bypassBlocks (4);
    CHECK (! engine.isRecording());
    CHECK (spy.changes == told && ! spy.gestureOpen);
    // ... the pass merged into the track is an edit: told once, with a new value
    const float before = param->getValue();
    CHECK (pumpUntil (engine, [&] { return ! engine.document().tracks.empty(); }, 5000));
    CHECK (settle (engine));
    CHECK (engine.document().tracks.size() == 1);
    CHECK (spy.changes >= told + 1 && param->getValue() != before);
    CHECK (spy.gestures == spy.changes && ! spy.gestureOpen);

    // bypassing again with the take over: nothing new
    pastThrottle (engine);
    const int afterMerge = spy.changes;
    bypassBlocks (4);
    pastThrottle (engine);
    CHECK (spy.changes == afterMerge);
    CHECK (spy.displayUpdates == 0);
    p.removeListener (&spy);
}

VM_TEST ("the VST3 tells the host about edits with setDirty (nonParameterStateChanged), without parameters")
{
    auto processor = makeProcessor (juce::AudioProcessor::wrapperType_VST3);
    auto& p = *processor;
    CHECK (p.stateRevisionParameter() == nullptr);
    WrapperSpy spy;
    p.addListener (&spy);
    p.prepareToPlay (rate, blockSize);
    p.engine().addTrack (makeAudio (1.0, rate, 1, 3), "one");
    CHECK (settle (p.engine()));
    CHECK (spy.displayUpdates >= 1 && spy.nonParameterState && ! spy.parameterInfo);
    CHECK (spy.changes == 0);
    p.removeListener (&spy);
}
