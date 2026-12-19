// Plugin playback at the seams: where transferred material ends inside a note and the host's audio goes on
// (R1b-01), and what the first block plays when processing resumes after the host stopped calling, after a
// bypass or with the host's cursor moved (R1b-04).
#include "EngineTestKit.h"
#include <atomic>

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

/** A sustained harmonic tone (G3), the same at every timeline position whatever block it is played in. */
float tone (std::int64_t pos)
{
    const double w = 6.283185307179586 * 196.0 / rate;
    double v = 0.0;
    for (int h = 1; h <= 6; ++h) v += std::sin (w * double (h) * double (pos)) / double (h);
    return float (0.25 * v);
}

/** A host calling Engine::process block by block on a fake clock; records the output by timeline position. */
struct Host
{
    explicit Host (Engine& e) : engine (e), buffer (2, blockSize)
    {
        engine.prepare (rate, blockSize);
        engine.update();
    }

    /** One block at pos with the tone or silence as input; returns channel 0 of the output. */
    std::vector<float> block (bool playing, bool toneInput)
    {
        HostTransport h;
        h.playing = playing;
        h.hasTimeSamples = true;
        h.timeSamples = pos;
        h.timeSeconds = double (pos) / rate;
        h.bpm = 120.0;
        for (int i = 0; i < blockSize; ++i)
        {
            const float x = toneInput ? tone (pos + i) : 0.0f;
            buffer.setSample (0, i, x);
            buffer.setSample (1, i, 0.8f * x);
        }
        engine.process (buffer, &h, offline);
        std::vector<float> out (buffer.getReadPointer (0), buffer.getReadPointer (0) + blockSize);
        if (playing) pos += blockSize;
        advanceClock (blockMs);
        return out;
    }
    /** Plays the tone from `from` to at least `to`; returns the output from `from` on. */
    std::vector<float> play (std::int64_t from, std::int64_t to)
    {
        pos = from;
        std::vector<float> out;
        for (int k = 0; pos < to; ++k)
        {
            const auto b = block (true, true);
            out.insert (out.end(), b.begin(), b.end());
            if (k % 8 == 0) engine.update();
        }
        return out;
    }
    void stopped (int blocks = 3)
    {
        for (int k = 0; k < blocks; ++k) block (false, false);
    }
    /** The host does not call process() for a while; the message thread runs. */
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
    bool offline = false;
};

Engine::Options hostedOptions()
{
    auto o = manualOptions();
    o.hosted = true;
    o.clock = &fakeClock;
    return o;
}

constexpr std::int64_t takeStart = 22050 + 77; // 0.5 s

/** Transfers 1.5 s of the sustained tone starting at takeStart; the host stops while the tone goes on.
    Returns the end of the material on the timeline (samples), or -1. */
std::int64_t transferToneStoppedMidNote (Engine& engine, Host& host)
{
    engine.setTransferArmed (true);
    host.play (takeStart, takeStart + std::int64_t (1.5 * rate));
    const auto end = host.pos;
    host.stopped();
    if (! settle (engine) || engine.document().tracks.size() != 1) return -1;
    const auto& t = engine.document().tracks.front();
    if (t.notes.empty()) return -1;
    std::printf ("    material ends at %.4f s; last note %.4f - %.4f s (%d notes)\n", double (end) / rate, t.notes.back().start,
                 t.notes.back().end, int (t.notes.size()));
    return end;
}

double rmsOf (const float* x, int n)
{
    double e = 0.0;
    for (int i = 0; i < n; ++i) e += double (x[i]) * double (x[i]);
    return std::sqrt (e / double (n));
}

double maxStep (const float* x, int n)
{
    double s = 0.0;
    for (int i = 1; i < n; ++i) s = std::max (s, double (std::abs (x[i] - x[i - 1])));
    return s;
}
} // namespace

VM_TEST ("plugin: a transfer that stops in the middle of a note hands back to the host's audio without a dip or a step (R1b-01)")
{
    Engine engine (hostedOptions());
    Host host (engine);
    const auto end = transferToneStoppedMidNote (engine, host);
    CHECK (end > 0);
    if (end <= 0) return;
    CHECK (! engine.isTransferArmed());
    const auto id = engine.document().tracks.front().id;

    // The host plays on past the end of the transfer: its tone simply goes on.
    const std::int64_t from = end - std::int64_t (0.5 * rate), to = end + std::int64_t (0.5 * rate);
    const auto expectedAt = [&] (std::int64_t p) { return tone (p); };

    // unedited: the output is the host's audio, across the end too
    {
        const auto out = host.play (from, to);
        host.stopped();
        double worst = 0.0;
        std::int64_t worstAt = 0;
        for (std::size_t i = 0; i < out.size(); ++i)
        {
            const double d = std::abs (double (out[i]) - double (expectedAt (from + std::int64_t (i))));
            if (d > worst) worst = d, worstAt = from + std::int64_t (i);
        }
        std::printf ("    unedited: worst difference to the input %.6f at %+.2f ms from the end\n", worst, 1000.0 * double (worstAt - end) / rate);
        CHECK (worst < 1.0e-4);
    }

    // edited (+2 semitones): the edited note hands over to the host's audio with a short crossfade, no dip, no step
    engine.session().perform ("Shift", [&] (Document& d)
    {
        for (auto& n : d.findTrack (id)->notes) n.pitchShift = 2.0f;
        return RenderRanges().addTrack (id);
    });
    CHECK (settle (engine));
    {
        const auto out = host.play (from, to);
        host.stopped();
        std::vector<float> in (out.size());
        for (std::size_t i = 0; i < in.size(); ++i) in[i] = expectedAt (from + std::int64_t (i));
        // level per period of the tone (225 samples), against the input's over the same samples
        const int e = int (end - from), w = 225, span = int (0.03 * rate);
        double lowest = 1.0e9, lowestAt = 0.0;
        for (int a = e - span; a + w <= e + span; a += 16)
        {
            const double r = rmsOf (out.data() + a, w) / rmsOf (in.data() + a, w);
            if (r < lowest) lowest = r, lowestAt = 1000.0 * double (a + w / 2 - e) / rate;
        }
        const double step = maxStep (out.data() + e - span, 2 * span), inputStep = maxStep (in.data() + e - span, 2 * span);
        std::printf ("    edited: lowest level %.3f of the input's (at %+.2f ms), largest step %.4f (input %.4f)\n", lowest, lowestAt, step,
                     inputStep);
        CHECK (lowest > 0.6);
        CHECK (step < 1.5 * inputStep + 0.01);
        // and it is edited up to the end: shortly before it the output is not the input
        CHECK (rmsOf (out.data() + e - span, span / 2) > 0.0 && maxDifference (std::vector<float> (out.begin() + e - span, out.begin() + e - span / 2),
                                                                                std::vector<float> (in.begin() + e - span, in.begin() + e - span / 2)) > 0.05);
        // after the end: the host's audio
        CHECK (maxDifference (std::vector<float> (out.begin() + e + 2, out.end()), std::vector<float> (in.begin() + e + 2, in.end())) < 1.0e-6);
    }
}

VM_TEST ("plugin: nothing from before plays when processing resumes after a pause, a bypass or a cursor move (R1b-04)")
{
    Engine engine (hostedOptions());
    Host host (engine);
    const auto end = transferToneStoppedMidNote (engine, host);
    CHECK (end > 0);
    if (end <= 0) return;
    const auto& track = engine.document().tracks.front();
    const auto id = track.id;
    // edited, so that the edited audio and the host's audio differ everywhere
    engine.session().perform ("Shift", [&] (Document& d)
    {
        for (auto& n : d.findTrack (id)->notes) n.pitchShift = 3.0f;
        return RenderRanges().addTrack (id);
    });
    CHECK (settle (engine));
    const std::int64_t a = takeStart + std::int64_t (0.4 * rate), b = takeStart + std::int64_t (0.9 * rate);
    const auto isSilent = [] (const std::vector<float>& x) { return energy (x) == 0.0; };

    // reference: stopping where playback is fades the edited audio out there
    host.play (a, b);
    const auto stopPos = host.pos;
    const auto fadeHere = host.block (false, false);
    CHECK (! isSilent (fadeHere));
    host.stopped();

    // the host moves its cursor back with the stopped block (e.g. to where playback started): the fade is the
    // same, from where playback was, not audio from the new cursor position
    host.play (a, b);
    CHECK (host.pos == stopPos);
    host.pos = a;
    const auto fadeMoved = host.block (false, false);
    std::printf ("    stop fade with the cursor moved back: difference %.6f\n", maxDifference (fadeMoved, fadeHere));
    CHECK (maxDifference (fadeMoved, fadeHere) < 1.0e-6);
    host.stopped();

    // the host stops calling in the middle of playback (no stopped block), and calls again much later with its
    // transport stopped somewhere else: nothing from before is faded out
    host.play (a, b);
    host.silence (2000.0);
    host.pos = a;
    CHECK (isSilent (host.block (false, false)));
    host.stopped();

    // ... or playing somewhere else: the edited audio there fades in from the input, no audio from before
    host.play (a, b);
    host.silence (2000.0);
    {
        host.pos = a;
        const auto out = host.block (true, true);
        std::vector<float> in (8);
        for (int i = 0; i < 8; ++i) in[std::size_t (i)] = tone (a + i);
        const auto d = maxDifference (std::vector<float> (out.begin(), out.begin() + 8), in);
        std::printf ("    playing elsewhere after a pause: first samples differ from the input by %.4f\n", d);
        // starts with the input and crossfades to the edited audio (stale state would start with the edited audio,
        // which differs from the input by up to 0.4 there)
        CHECK (std::abs (out[0] - in[0]) < 0.003 && d < 0.03);
        host.stopped();
    }

    // bypassed in the middle of playback: when the host calls again, playback starts afresh
    host.play (a, b);
    for (int k = 0; k < 4; ++k)
    {
        engine.processBypassed();
        advanceClock (blockMs);
    }
    CHECK (isSilent (host.block (false, false)));
    host.stopped();

    // an audition asked for while the host does not call is not played when it calls again later (e.g. at the
    // start of a bounce)
    const auto noteId = track.notes.front().id;
    engine.auditionNote (id, noteId);
    host.silence (2000.0);
    host.pos = 0;
    CHECK (isSilent (host.block (false, false)));
    CHECK (isSilent (host.block (false, false)));
    // ... nor one asked for just before a bypass
    engine.auditionNote (id, noteId);
    engine.processBypassed();
    CHECK (isSilent (host.block (false, false)));
    // ... nor in an offline bounce (before the material: the input there is silence)
    engine.auditionNote (id, noteId);
    host.offline = true;
    host.pos = 0;
    CHECK (isSilent (host.block (true, false)));
    host.offline = false;
    host.stopped();
    // one asked for while the host calls plays at once
    engine.auditionNote (id, noteId);
    bool heard = false;
    for (int k = 0; k < 10; ++k) heard = heard || ! isSilent (host.block (false, false));
    CHECK (heard);
}
