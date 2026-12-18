// R1-11: the host's region moves after a transfer. Coverage is trimmed to audible material plus what notes need,
// and the audio thread passes the input through where it no longer matches the transferred audio.
#include "EngineTestKit.h"
#include <atomic>
#include <functional>

using namespace vm;
using namespace vmtest;

namespace
{
constexpr double rate = 44100.0;
constexpr int blockSize = 512;

std::atomic<double> fakeNow { 1000.0 };
double fakeClock() { return fakeNow.load(); }

Engine::Options hostedOptions()
{
    auto o = manualOptions();
    o.hosted = true;
    o.clock = &fakeClock;
    return o;
}

std::int64_t at (double seconds) { return (std::int64_t) std::llround (seconds * rate); }

/** A host playing a track whose audio is input(timeline sample) (right channel at half level). */
struct RegionHost
{
    explicit RegionHost (Engine& e) : engine (e), buffer (2, blockSize)
    {
        engine.prepare (rate, blockSize);
        engine.update();
    }

    /** Plays [from, to) (whole blocks); returns the output of both channels. */
    std::vector<std::vector<float>> play (std::int64_t from, std::int64_t to, const std::function<float (std::int64_t)>& input)
    {
        std::vector<std::vector<float>> out (2);
        int k = 0;
        for (auto pos = from; pos < to; pos += blockSize, ++k)
        {
            HostTransport h;
            h.playing = true;
            h.hasTimeSamples = true;
            h.timeSamples = pos;
            h.timeSeconds = double (pos) / rate;
            h.bpm = 120.0;
            for (int i = 0; i < blockSize; ++i)
            {
                buffer.setSample (0, i, input (pos + i));
                buffer.setSample (1, i, 0.5f * input (pos + i));
            }
            engine.process (buffer, &h);
            for (int c = 0; c < 2; ++c) out[std::size_t (c)].insert (out[std::size_t (c)].end(), buffer.getReadPointer (c), buffer.getReadPointer (c) + blockSize);
            fakeNow.store (fakeNow.load() + 1000.0 * blockSize / rate);
            if (k % 8 == 0) engine.update();
        }
        stop();
        return out;
    }
    void stop()
    {
        HostTransport h;
        h.hasTimeSamples = true;
        for (int i = 0; i < blockSize; ++i) buffer.setSample (0, i, 0.0f), buffer.setSample (1, i, 0.0f);
        for (int k = 0; k < 2; ++k) engine.process (buffer, &h);
        engine.update();
    }

    Engine& engine;
    juce::AudioBuffer<float> buffer;
};

/** A transferred take: a melody of 1.5 s, then 2 s of the silence a host renders after the region. Every note
    is edited (+2 semitones), so the edited audio differs from the input everywhere. */
struct Take
{
    Engine engine { hostedOptions() };
    RegionHost host { engine };
    std::shared_ptr<AudioData> melody = makeAudio (1.5, rate, 1, 2);
    TrackId id = 0;

    float original (std::int64_t p) const
    {
        return p >= 0 && p < (std::int64_t) melody->numFrames() ? melody->channels[0][std::size_t (p)] : 0.0f;
    }
    std::function<float (std::int64_t)> shifted (double seconds, float gain = 1.0f) const
    {
        return [this, by = at (seconds), gain] (std::int64_t p) { return gain * original (p - by); };
    }

    bool record()
    {
        engine.setTransferArmed (true);
        host.play (0, at (3.5), shifted (0.0));
        if (! settle (engine) || engine.document().tracks.size() != 1) return false;
        const auto& t = engine.document().tracks.front();
        id = t.id;
        if (t.notes.size() < 3) return false;
        engine.session().perform ("Pitch", [&] (Document& d)
        {
            for (auto& n : d.findTrack (id)->notes) n.pitchShift = 2.0f;
            return RenderRanges();
        });
        return settle (engine);
    }
    const Track& track() const { return *engine.document().findTrack (id); }
    std::vector<float> rendered (std::int64_t from, std::int64_t to) const
    {
        std::vector<std::vector<float>> out;
        engine.readRenderedAudio (id, from, int (to - from), out);
        return out.empty() ? std::vector<float> (std::size_t (to - from), 0.0f) : out[0];
    }
};

/** Largest |out[i] - want(i)| over the samples [a, b) of an output that started at `from`. */
double worstOver (const std::vector<float>& out, std::int64_t from, std::int64_t a, std::int64_t b, const std::function<float (std::int64_t)>& want)
{
    double worst = 0.0;
    for (auto p = a; p < b; ++p) worst = std::max (worst, double (std::abs (out[std::size_t (p - from)] - want (p))));
    return worst;
}
} // namespace

VM_TEST ("region sync: a transfer's silent tail is no material, a note moved there is heard (R1-11)")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    const auto* extra = take.engine.session().trackExtra (take.id);
    CHECK (extra != nullptr && extra->material.size() == 1);
    if (extra == nullptr || extra->material.size() != 1) return;
    CHECK_NEAR (extra->material[0].start, 0.0, 1e-9);
    CHECK (extra->material[0].end > 1.49 && extra->material[0].end < 1.56); // not the 3.5 s that were recorded
    CHECK (take.track().audio->duration() > 3.4);                           // (the audio itself is kept)

    // Other audio where the silent tail was recorded passes through, also without the match check.
    take.engine.setHostMatchCheck (false);
    const auto other = [] (std::int64_t p) { return signalAt (9, p); };
    const auto out = take.host.play (0, at (3.5), [&] (std::int64_t p) { return p < at (2.0) ? take.original (p) : other (p); });
    CHECK (worstOver (out[0], 0, at (1.6), at (3.49), [&] (std::int64_t p) { return p < at (2.0) ? 0.0f : other (p); }) == 0.0);
    // ... while the material plays the edits
    const auto edited = take.rendered (at (0.05), at (1.45));
    CHECK (worstOver (out[0], 0, at (0.05), at (1.45), [&] (std::int64_t p) { return edited[std::size_t (p - at (0.05))]; }) < 1.0e-6);
    take.engine.setHostMatchCheck (true);

    // A note moved into the tail is heard there, and its old place plays what the edit left there (silence).
    const auto& first = take.track().notes.front();
    const auto noteId = first.id;
    const double oldStart = first.start, oldEnd = first.end, by = 2.5 - first.start;
    take.engine.session().perform ("Move", [&] (Document& d)
    {
        auto* n = d.findTrack (take.id)->findNote (noteId);
        n->start += by;
        n->end += by;
        for (auto& h : n->timeHandles) h.dstTime += by;
        return RenderRanges();
    });
    CHECK (settle (take.engine));
    const auto mismatches = take.engine.hostMismatch().serial;
    const auto moved = take.host.play (0, at (3.5), take.shifted (0.0));
    const auto newA = at (oldStart + by + 0.02), newB = at (oldEnd + by - 0.02);
    const auto movedRender = take.rendered (newA, newB);
    CHECK (energy (movedRender) > 1.0);
    CHECK (worstOver (moved[0], 0, newA, newB, [&] (std::int64_t p) { return movedRender[std::size_t (p - newA)]; }) < 1.0e-6);
    const auto oldA = at (oldStart + 0.02), oldB = at (oldEnd - 0.02);
    const auto oldRender = take.rendered (oldA, oldB);
    CHECK (worstOver (moved[0], 0, oldA, oldB, [&] (std::int64_t p) { return oldRender[std::size_t (p - oldA)]; }) < 1.0e-6);
    CHECK (take.engine.hostMismatch().serial == mismatches); // input and transfer agree everywhere
}

VM_TEST ("region sync: an unmoved region plays bit-identical edits with the match check on, also at another gain")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    for (const float gain : { 1.0f, 0.25f, 3.0f }) // region gain, a fader before the plugin, a pre-FX gain plugin
    {
        const auto input = take.shifted (0.0, gain);
        take.engine.setHostMatchCheck (false);
        const auto reference = take.host.play (0, at (2.0), input);
        take.engine.setHostMatchCheck (true);
        const auto mismatches = take.engine.hostMismatch().serial;
        const auto checked = take.host.play (0, at (2.0), input);
        CHECK (take.engine.hostMismatch().serial == mismatches);
        CHECK (checked[0] == reference[0] && checked[1] == reference[1]);
        const auto edited = take.rendered (at (0.05), at (1.45));
        CHECK (worstOver (checked[0], 0, at (0.05), at (1.45), [&] (std::int64_t p) { return edited[std::size_t (p - at (0.05))]; }) < 1.0e-6);
    }
}

VM_TEST ("region sync: a region moved after the transfer passes through, and the edits come back when it is moved back")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    const auto edited = take.rendered (0, at (1.5));
    const auto editedAt = [&] (std::int64_t p) { return edited[std::size_t (p)]; };

    // moved by +2 s (as in R1-11): silence under the old place, the region after the material
    auto before = take.engine.hostMismatch().serial;
    const auto away = take.shifted (2.0);
    auto out = take.host.play (0, at (3.5), away);
    CHECK (take.engine.hostMismatch().serial == before + 1);
    CHECK (take.engine.hostMismatch().atSeconds < 0.1);
    CHECK (worstOver (out[0], 0, at (0.06), at (3.49), away) == 0.0); // after the detection: exactly the input
    CHECK (worstOver (out[1], 0, at (0.06), at (3.49), [&] (std::int64_t p) { return 0.5f * away (p); }) == 0.0);

    // the next playback passes it through from the start (the verdict is kept)
    out = take.host.play (0, at (1.0), away);
    CHECK (worstOver (out[0], 0, 0, at (1.0), away) == 0.0);
    CHECK (take.engine.hostMismatch().serial == before + 1);

    // moved back: the edits are heard again after a few windows
    out = take.host.play (0, at (1.5), take.shifted (0.0));
    CHECK (worstOver (out[0], 0, at (0.15), at (1.45), editedAt) < 1.0e-6);

    // moved by a fraction of a note: other notes under the covered range, judged by the correlation
    before = take.engine.hostMismatch().serial;
    const auto nudged = take.shifted (0.21);
    out = take.host.play (0, at (1.8), nudged);
    CHECK (take.engine.hostMismatch().serial == before + 1);
    CHECK (worstOver (out[0], 0, at (0.1), at (1.79), nudged) == 0.0);
}

VM_TEST ("region sync: a project from before the trim (the silent tail is material) passes a region moved into the tail through")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    const auto id = take.id;
    take.engine.session().performOnState ("Old Material", [&] (ProjectState& s)
    {
        s.extras[id].material = { { 0.0, 3.5 } }; // as transfers saved it before R1-11: the whole recorded span
        return RenderRanges().addTrack (id);
    });
    CHECK (settle (take.engine));
    const auto before = take.engine.hostMismatch().serial;
    const auto away = take.shifted (2.0);
    // playback starts in the tail, where the moved region now is: recorded silence against sound
    const auto from = at (2.0);
    const auto out = take.host.play (from, at (3.5), away);
    CHECK (take.engine.hostMismatch().serial == before + 1);
    CHECK (take.engine.hostMismatch().atSeconds < 2.1);
    CHECK (worstOver (out[0], from, at (2.08), at (3.49), away) == 0.0); // not muted
}
