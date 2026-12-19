// Round 4 (Logic): "Play Edits Anyway" after a region moved +4 s (R4-01, R4-02) and a region moved far away from a
// transfer that started with the region (R4-03). The hosts here call the plugin as Logic does: during playback only
// from about 0.6 s before a region to about 3 s after its end, without a stopped block in between.
#include "EngineTestKit.h"
#include <cstdio>
#include <functional>

using namespace vm;
using namespace vmtest;

namespace
{
constexpr double rate = 48000.0;
int blockSize = 512; // the host's block size (tests may change it before LogicHost::play)

std::atomic<double> fakeNow { 1000.0 };
double fakeClock() { return fakeNow.load(); }

std::int64_t at (double seconds) { return (std::int64_t) std::llround (seconds * rate); }

/** The test project's sines.wav: C4 E4 G4 A4 F4, 1 s each, 20 ms fades, three harmonics. */
std::vector<float> sines()
{
    std::vector<float> out;
    for (const int midi : { 60, 64, 67, 69, 65 })
    {
        const double f = 440.0 * std::pow (2.0, (midi - 69) / 12.0);
        for (std::int64_t i = 0; i < at (1.0); ++i)
        {
            const double t = double (i) / rate;
            const double e = std::min ({ 1.0, t / 0.02, (1.0 - t) / 0.02 });
            const double w = 6.283185307179586 * f * t;
            out.push_back (float (0.4 * e * (std::sin (w) + 0.3 * std::sin (2.0 * w) + 0.15 * std::sin (3.0 * w))));
        }
    }
    return out;
}

/** A track with the region `source` at `regionAt` seconds, played by a host that calls the plugin as Logic does. */
struct LogicHost
{
    explicit LogicHost (Engine& e, int channels) : engine (e), buffer (channels, blockSize)
    {
        engine.prepare (rate, 4096);
        engine.update();
    }

    /** Playback (or an offline bounce) over [from, to): the plugin is called only from 0.6 s before the region
        to 3 s after its end. No stopped block follows (Logic stops calling). Returns the output (channel 0) over
        [from, to), silence where the plugin was not called. */
    std::vector<float> play (std::int64_t from, std::int64_t to, bool offline = false)
    {
        buffer.setSize (buffer.getNumChannels(), blockSize, false, false, true);
        std::vector<float> out (std::size_t (to - from), 0.0f);
        auto first = std::max (from, at (regionAt - 0.6)), last = std::min (to, at (regionAt) + (std::int64_t) source.size() + at (3.0));
        if (callsEverywhere) first = from, last = to;
        int k = 0;
        for (auto pos = first; pos < last; pos += blockSize, ++k)
        {
            HostTransport h;
            h.playing = true;
            h.hasTimeSamples = true;
            h.timeSamples = pos + ((k % 2) == 1 ? jitter : 0);
            h.timeSeconds = double (pos) / rate;
            h.bpm = 120.0;
            for (int c = 0; c < buffer.getNumChannels(); ++c)
                for (int i = 0; i < blockSize; ++i) buffer.setSample (c, i, input (pos + i));
            engine.process (buffer, &h, offline);
            for (int i = 0; i < blockSize && pos + i < to; ++i) out[std::size_t (pos + i - from)] = buffer.getSample (0, i);
            fakeNow.store (fakeNow.load() + 1000.0 * blockSize / rate);
            if (k % 8 == 0) engine.update();
        }
        fakeNow.store (fakeNow.load() + 5000.0); // the host was stopped a while later
        engine.update();
        return out;
    }
    float input (std::int64_t p) const
    {
        const auto q = p - at (regionAt);
        if (q < 0 || q >= (std::int64_t) source.size() || (cutAt >= 0 && q >= cutAt)) return 0.0f;
        // a linear fade-out over the last `fade` samples before the cut
        const float g = cutAt >= 0 && fade > 0 && q >= cutAt - fade ? float (cutAt - q) / float (fade) : 1.0f;
        return source[std::size_t (q)] * g;
    }

    Engine& engine;
    juce::AudioBuffer<float> buffer;
    std::vector<float> source = sines();
    double regionAt = 0.0;
    std::int64_t cutAt = -1; // >= 0: the region ends here (samples into it)
    std::int64_t fade = 0;   // > 0: ... with a linear fade-out over this many samples before it
    bool callsEverywhere = false; // a host that calls the plugin throughout the playback
    int jitter = 0; // added to the position the host reports at every other block
};

Engine::Options options()
{
    auto o = manualOptions();
    o.hosted = true;
    o.clock = &fakeClock;
    return o;
}

/** Transfers the region at `regionAt` (played from before it), then edits notes 3 and 5 as in the test project. */
bool transferAndEdit (Engine& engine, LogicHost& host, double regionAt)
{
    host.regionAt = regionAt;
    engine.setTransferArmed (true);
    host.play (0, at (regionAt + 8.0));
    fakeNow.store (fakeNow.load() + 60000.0); // (a minute later: no playback that goes on from the transfer)
    if (! settle (engine) || engine.document().tracks.size() != 1) return false;
    const auto id = engine.document().tracks.front().id;
    if (engine.document().tracks.front().notes.size() != 5) return false;
    engine.session().perform ("Pitch", [&] (Document& d)
    {
        auto& notes = d.findTrack (id)->notes;
        notes[2].pitchShift = -2.0f; // G4 -> F4
        notes[4].pitchShift = 4.0f;  // F4 -> A4
        return RenderRanges();
    });
    return settle (engine);
}

std::vector<float> rendered (Engine& engine, std::int64_t from, std::int64_t to)
{
    std::vector<std::vector<float>> out;
    engine.readRenderedAudio (engine.document().tracks.front().id, from, int (to - from), out);
    return out.empty() ? std::vector<float> (std::size_t (to - from), 0.0f) : out[0];
}

/** RMS of out over [a, b) (timeline samples, out starting at `from`). */
double rms (const std::vector<float>& out, std::int64_t from, std::int64_t a, std::int64_t b)
{
    double e = 0.0;
    for (auto p = a; p < b; ++p) e += double (out[std::size_t (p - from)]) * double (out[std::size_t (p - from)]);
    return std::sqrt (e / double (b - a));
}

/** Largest |out[p - from] - want(p)| over [a, b). */
double worstOver (const std::vector<float>& out, std::int64_t from, std::int64_t a, std::int64_t b, const std::function<float (std::int64_t)>& want)
{
    double worst = 0.0;
    for (auto p = a; p < b; ++p) worst = std::max (worst, double (std::abs (out[std::size_t (p - from)] - want (p))));
    return worst;
}

/** The lowest RMS over 1 ms of out, relative to the input's RMS there, over [a, b). */
double deepestDip (const std::vector<float>& out, std::int64_t from, const LogicHost& host, std::int64_t a, std::int64_t b)
{
    double worst = 1.0e9;
    const auto ms = at (0.001);
    for (auto p = a; p + ms <= b; p += ms / 4)
    {
        double e = 0.0, in = 0.0;
        for (auto q = p; q < p + ms; ++q)
        {
            e += double (out[std::size_t (q - from)]) * double (out[std::size_t (q - from)]);
            in += double (host.input (q)) * double (host.input (q));
        }
        if (in > 0.0) worst = std::min (worst, std::sqrt (e / in));
    }
    return worst;
}

/** The largest sample-to-sample step of v (starting at `from`) over [a, b). */
double maxStep (const std::vector<float>& v, std::int64_t from, std::int64_t a, std::int64_t b)
{
    double s = 0.0;
    for (auto p = a; p < b; ++p) s = std::max (s, double (std::abs (v[std::size_t (p - from)] - v[std::size_t (p - 1 - from)])));
    return s;
}
} // namespace

VM_TEST ("region sync R4: Play Edits Anyway after a +4 s move plays the edits wherever the host calls the plugin, faded in from silence (R4-01)")
{
    Engine engine (options());
    LogicHost host (engine, 1);
    CHECK (transferAndEdit (engine, host, 2.0));
    if (engine.document().tracks.empty()) return;
    const auto edits = rendered (engine, 0, at (11.0));

    // Nudged +2 bars: the host plays the region at 6-11 s. Logic calls the plugin only from 0.6 s before it on, so
    // the first thing it hears is digital silence under the transferred A4 at 5.4 s: the notice names that place.
    host.regionAt = 6.0;
    host.play (0, at (14.0));
    const auto place = engine.pendingHostMismatchPlace();
    CHECK (place.has_value() && std::abs (place->atSeconds - 5.4) < 0.03 && place->heardAtSeconds < 0.0);
    engine.setHostMatchCheck (false); // "Play Edits Anyway"

    // Offline bounce of 0-11 s: the plugin plays the edits from where it is first called (5.4 s, in the middle of
    // the A4). They fade in from the host's silence over 20 ms instead of the 5 ms of a crossfade.
    const auto out = host.play (0, at (11.0), true);
    std::printf ("    RMS of the first 5 ms at 5.4 s: %.3f (edits %.3f)\n", rms (out, 0, at (5.4), at (5.405)), rms (edits, 0, at (5.4), at (5.405)));
    CHECK (rms (out, 0, at (5.4), at (5.405)) < 0.25 * rms (edits, 0, at (5.4), at (5.405)));
    CHECK (rms (out, 0, at (5.41), at (5.415)) < 0.8 * rms (edits, 0, at (5.41), at (5.415)));
    CHECK (worstOver (out, 0, at (5.421), at (6.95), [&] (std::int64_t p) { return edits[std::size_t (p)]; }) < 1.0e-6);
    double step = 0.0; // no sample-to-sample jump larger than the steady note has
    for (auto p = at (5.4); p < at (5.43); ++p) step = std::max (step, double (std::abs (out[std::size_t (p)] - out[std::size_t (p - 1)])));
    double steady = 0.0;
    for (auto p = at (5.5); p < at (5.6); ++p) steady = std::max (steady, double (std::abs (edits[std::size_t (p)] - edits[std::size_t (p - 1)])));
    CHECK (step <= steady * 1.01);

    // a host that calls the plugin throughout gets the edits over the whole transferred range
    host.callsEverywhere = true;
    const auto everywhere = host.play (0, at (11.0), true);
    CHECK (worstOver (everywhere, 0, at (2.05), at (6.95), [&] (std::int64_t p) { return edits[std::size_t (p)]; }) < 1.0e-6);

    // a playback that starts in place (the host plays the same note) still crossfades within 5 ms
    host.callsEverywhere = false;
    host.regionAt = 2.0;
    engine.setHostMatchCheck (true);
    std::vector<float> inPlace (std::size_t (at (0.1)));
    {
        juce::AudioBuffer<float> b (1, blockSize);
        for (auto pos = at (3.3); pos < at (3.4); pos += blockSize)
        {
            HostTransport h;
            h.playing = true;
            h.hasTimeSamples = true;
            h.timeSamples = pos;
            for (int i = 0; i < blockSize; ++i) b.setSample (0, i, host.input (pos + i));
            engine.process (b, &h, false);
            for (int i = 0; i < blockSize && pos + i < at (3.4); ++i) inPlace[std::size_t (pos + i - at (3.3))] = b.getSample (0, i);
        }
    }
    CHECK (worstOver (inPlace, at (3.3), at (3.3) + at (0.0055), at (3.4), [&] (std::int64_t p) { return edits[std::size_t (p)]; }) < 1.0e-6);
}

VM_TEST ("region sync R4: where the edits end under the host's sound, the host's audio comes in without a dip (R4-02)")
{
    // Transferred with the region cut short in the middle of its last note (6.5 s), the edits stop there; the host
    // then plays the region at its full length again (the last note goes on), with the check on and off.
    for (const bool check : { false, true })
    {
        Engine engine (options());
        LogicHost host (engine, 1);
        host.cutAt = at (4.5);
        CHECK (transferAndEdit (engine, host, 2.0));
        if (engine.document().tracks.empty()) return;
        const auto edits = rendered (engine, 0, at (8.0));
        host.cutAt = -1;
        engine.setHostMatchCheck (check);
        host.play (0, at (8.0)); // (a notice with the check on: the region is longer than was transferred)
        // the end of the edits: where they last sound
        auto last = at (6.6);
        while (last > at (6.0) && std::abs (edits[std::size_t (last)]) <= 1.0e-5f) --last;
        std::vector<float> in (std::size_t (at (8.0)));
        for (std::int64_t p = 0; p < at (8.0); ++p) in[std::size_t (p)] = host.input (p);
        const double steady = std::max (maxStep (in, 0, at (6.6), at (6.7)), maxStep (edits, 0, at (6.3), at (6.4)));
        // Every block size, with the edits ending at the start of a block (the crossfade then lies wholly in the
        // block before) or just after it, or well inside it. Logic calls the plugin from 1.4 s on: the playback
        // starts there or later, so that the first block starts where the alignment wants it.
        for (const int bs : { 32, 128, 512, 4096 })
            for (const int off : { 0, 1, 2, 8, 16, 64, 200 })
            {
                blockSize = bs;
                const auto first = at (1.4), from = first + ((last + 1 - off - first) % bs + bs) % bs;
                const auto out = host.play (from, at (8.0), true);
                const auto dip = deepestDip (out, from, host, last - at (0.02), last + at (0.03));
                const auto step = maxStep (out, from, last - at (0.01), last + at (0.01));
                std::printf ("    check %s, block %4d, the edits end %3d samples into a block: dip %.3f (%.1f dB), step %.2f x steady\n",
                             check ? "on " : "off", bs, int ((last + 1 - from) % bs), dip, 20.0 * std::log10 (std::max (dip, 1.0e-9)), step / steady);
                CHECK (dip > 0.5);
                CHECK (step <= 1.1 * steady);
                CHECK (worstOver (out, from, last + at (0.01), at (6.95), [&] (std::int64_t p) { return host.input (p); }) == 0.0);
            }
        blockSize = 512;
    }
}

VM_TEST ("region sync R4: where the transfer ended in a fade-out under the host's sound, the hand-over has no click at any block alignment (R4-02)")
{
    // As above, but the transferred region faded out over its last 20 ms: the hand-over is found inside the block
    // where the edits stop (not ahead of it). Where that is only a few samples into a block, the crossfade must still
    // have its usual slope (not one squeezed into those samples). A natural fade dips by itself: only the step counts.
    for (const bool check : { false, true })
    {
        Engine engine (options());
        LogicHost host (engine, 1);
        host.cutAt = at (4.5);
        host.fade = at (0.02);
        CHECK (transferAndEdit (engine, host, 2.0));
        if (engine.document().tracks.empty()) return;
        const auto edits = rendered (engine, 0, at (8.0));
        host.cutAt = -1;
        host.fade = 0;
        engine.setHostMatchCheck (check);
        host.play (0, at (8.0));
        auto last = at (6.6);
        while (last > at (6.0) && std::abs (edits[std::size_t (last)]) <= 1.0e-5f) --last;
        std::vector<float> in (std::size_t (at (8.0)));
        for (std::int64_t p = 0; p < at (8.0); ++p) in[std::size_t (p)] = host.input (p);
        const double steady = std::max (maxStep (in, 0, at (6.6), at (6.7)), maxStep (edits, 0, at (6.3), at (6.4)));
        for (const int bs : { 32, 128, 512, 4096 })
            for (const int off : { 0, 1, 2, 4, 8, 12, 16, 64, 200 })
            {
                blockSize = bs;
                const auto first = at (1.4), from = first + ((last + 1 - off - first) % bs + bs) % bs;
                const auto out = host.play (from, at (8.0), true);
                const auto step = maxStep (out, from, last - at (0.02), last + at (0.02));
                std::printf ("    fade, check %s, block %4d, the edits end %3d samples into a block: step %.2f x steady\n",
                             check ? "on " : "off", bs, int ((last + 1 - from) % bs), step / steady);
                CHECK (step <= 1.1 * steady);
            }
        blockSize = 512;
    }
}

VM_TEST ("region sync R4: a muted or turned-down last note before an in-place hard region cut is not played dry")
{
    // The region ends with a hard cut in its last note (6.5 s), played in place; the user muted that note (then
    // turned it down by 12 dB). The host's dry note is loud up to the cut: no crossfade to it may begin before.
    for (const bool muted : { true, false })
    {
        Engine engine (options());
        LogicHost host (engine, 1);
        host.cutAt = at (4.5);
        CHECK (transferAndEdit (engine, host, 2.0));
        if (engine.document().tracks.empty()) return;
        const auto id = engine.document().tracks.front().id;
        engine.session().perform ("Note", [&] (Document& d)
        {
            auto& note = d.findTrack (id)->notes[4];
            if (muted) note.muted = true;
            else note.gainDb = -12.0f;
            return RenderRanges();
        });
        CHECK (settle (engine));
        const auto q = at (6.5);
        double dryPeak = 0.0;
        for (auto p = q - at (0.015); p < q; ++p) dryPeak = std::max (dryPeak, double (std::abs (host.input (p))));
        CHECK (dryPeak > 0.1);
        for (const int bs : { 32, 512, 4096 })
            for (const int off : { 0, 64, 300 })
            {
                blockSize = bs;
                const auto first = at (1.4), from = first + ((q - off - first) % bs + bs) % bs;
                const auto out = host.play (from, at (8.0), true);
                double peak = 0.0;
                for (auto p = q - at (0.015); p < q; ++p) peak = std::max (peak, double (std::abs (out[std::size_t (p - from)])));
                std::printf ("    %s, block %4d, the cut %3d samples into a block: peak over the last 15 ms %.4f (dry %.3f)\n",
                             muted ? "muted" : "-12 dB", bs, int ((q - from) % bs), peak, dryPeak);
                if (muted) CHECK (peak < 1.0e-4);
                else CHECK (peak < 0.5 * dryPeak);
            }
        blockSize = 512;
    }
}

VM_TEST ("region sync R4: a host position that jitters by a sample does not restart the fade-in over edits in host silence (R4-01)")
{
    // The last note moved 0.15 s later, into the host's silence after the region, played in place by a host whose
    // position goes +0 / +1 sample from block to block (seconds only, a play rate other than 1).
    for (const int jitter : { 0, 1 })
    {
        Engine engine (options());
        LogicHost host (engine, 1);
        CHECK (transferAndEdit (engine, host, 2.0));
        if (engine.document().tracks.empty()) return;
        const auto id = engine.document().tracks.front().id;
        engine.session().perform ("Move", [&] (Document& d)
        {
            auto& note = d.findTrack (id)->notes[4];
            note.start += 0.15;
            note.end += 0.15;
            return RenderRanges();
        });
        CHECK (settle (engine));
        const auto edits = rendered (engine, 0, at (8.0));
        engine.setHostMatchCheck (false);
        host.callsEverywhere = true;
        host.jitter = jitter;
        const auto out = host.play (at (6.5), at (7.5), false);
        const auto a = at (7.02), b = at (7.12);
        const double outRms = rms (out, at (6.5), a, b), editsRms = rms (edits, 0, a, b);
        const double worst = worstOver (out, at (6.5), a, b, [&] (std::int64_t p) { return edits[std::size_t (p)]; });
        std::printf ("    jitter %d: edits RMS %.3f, out RMS %.3f, worst difference %.3f\n", jitter, editsRms, outRms, worst);
        CHECK (outRms > 0.95 * editsRms);
        CHECK (worst < 0.06); // (a sample's offset of the edits at every other block)
    }
}

VM_TEST ("region sync R4: playback started just before a note in place hears its edits after the usual crossfade, not the slow fade-in")
{
    // The first note edited too; the host plays the region in place, playback starts 10 ms before it (host silence).
    Engine engine (options());
    LogicHost host (engine, 1);
    CHECK (transferAndEdit (engine, host, 2.0));
    if (engine.document().tracks.empty()) return;
    const auto id = engine.document().tracks.front().id;
    engine.session().perform ("Pitch", [&] (Document& d)
    {
        d.findTrack (id)->notes[0].pitchShift = 3.0f;
        return RenderRanges();
    });
    CHECK (settle (engine));
    const auto edits = rendered (engine, 0, at (3.0));
    const auto from = at (1.99);
    const auto out = host.play (from, at (2.2));
    const double worst = worstOver (out, from, at (2.0) + at (0.003), at (2.1), [&] (std::int64_t p) { return edits[std::size_t (p)]; });
    std::printf ("    worst difference to the edits from 3 ms into the note: %.6f\n", worst);
    CHECK (worst < 1.0e-6);
}

VM_TEST ("region sync R4: a region moved far away from a transfer that started with it is found where it plays (R4-03)")
{
    // As on Audio 6: the region at 0 s, transferred from the start of the project (its first sample is the first
    // one recorded, nothing silent before it), then nudged to 14 s. Logic calls the plugin only near the region.
    for (const int channels : { 1, 2 })
    {
        Engine engine (options());
        LogicHost host (engine, channels);
        CHECK (transferAndEdit (engine, host, 0.0));
        if (engine.document().tracks.empty()) return;
        const auto before = engine.hostMismatch().serial;
        host.regionAt = 14.0;
        host.play (0, at (23.0));
        CHECK (engine.hostMismatch().serial == before + 1);
        const auto place = engine.pendingHostMismatchPlace();
        CHECK (place.has_value() && std::abs (place->atSeconds - 0.0) < 0.01 && std::abs (place->heardAtSeconds - 14.0) < 0.01);

        // in place again, nothing is news
        engine.acknowledgeHostMismatch();
        host.regionAt = 0.0;
        const auto inPlace = engine.hostMismatch().serial;
        host.play (0, at (9.0));
        CHECK (engine.hostMismatch().serial == inPlace);
    }
}
