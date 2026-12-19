// Seams between transfer passes inside continuous material (R3-03) and the hand-over at the start of the material
// (R3-05). A host may fade its audio into the plugin at the edges of a pass: Logic fades the input out and then
// feeds a block of silence when its bypass is switched on in the middle of playback, and starts playback with a
// short fade. A later pass that ends (or starts) like that over earlier material of the same audio must not put the
// fade and the silence into the track: the earlier material stays there.
#include "EngineTestKit.h"
#include <atomic>
#include <cstdio>
#include <functional>

using namespace vm;
using namespace vmtest;

namespace
{
constexpr double rate = 44100.0;
constexpr int blockSize = 512;
constexpr double blockMs = 1000.0 * blockSize / rate;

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

/** A sustained harmonic tone (A3) with a slow vibrato, the same at every timeline position. */
float tone (std::int64_t pos)
{
    const double t = double (pos) / rate, twoPi = 6.283185307179586;
    const double phase = twoPi * 220.0 * t + 0.6 * std::sin (twoPi * 5.0 * t);
    double v = 0.0;
    for (int h = 1; h <= 6; ++h) v += std::sin (phase * h) / double (h);
    return float (0.25 * v);
}

/** A host that plays input(timeline sample) block by block (right channel at 0.8). */
struct Host
{
    explicit Host (Engine& e) : engine (e), buffer (2, blockSize)
    {
        engine.prepare (rate, blockSize);
        engine.update();
    }

    std::vector<float> play (std::int64_t from, std::int64_t to, const std::function<float (std::int64_t)>& input, bool offline = false)
    {
        std::vector<float> out;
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
                buffer.setSample (1, i, 0.8f * input (pos + i));
            }
            engine.process (buffer, &h, offline);
            out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + blockSize);
            fakeNow.store (fakeNow.load() + blockMs);
            if (k % 8 == 0) engine.update();
        }
        return out;
    }
    void stop()
    {
        HostTransport h;
        h.hasTimeSamples = true;
        for (int k = 0; k < 3; ++k)
        {
            for (int i = 0; i < blockSize; ++i) buffer.setSample (0, i, 0.0f), buffer.setSample (1, i, 0.0f);
            engine.process (buffer, &h, false);
            fakeNow.store (fakeNow.load() + blockMs);
        }
        engine.update();
    }
    /** Records one pass of [from, to) with the given input; true once it is in the track. */
    bool transfer (std::int64_t from, std::int64_t to, const std::function<float (std::int64_t)>& input)
    {
        engine.setTransferArmed (true);
        play (from, to, input);
        stop();
        return settle (engine) && engine.document().tracks.size() == 1 && ! engine.document().tracks.front().notes.empty();
    }

    Engine& engine;
    juce::AudioBuffer<float> buffer;
};

/** The tone as a host plays it into the plugin for a pass of [from, to) that the host ends (or starts) with a
    linear fade of `fade` samples and then (before) `silence` samples of digital silence. */
std::function<float (std::int64_t)> hostFaded (std::int64_t from, std::int64_t to, int fadeOutLength, int silenceAfter,
                                                 int fadeInLength = 0, int silenceBefore = 0)
{
    return [=] (std::int64_t p)
    {
        if (p < from + silenceBefore || p >= to - silenceAfter) return 0.0f;
        float g = 1.0f;
        if (fadeInLength > 0) g = std::min (g, float (p - (from + silenceBefore)) / float (fadeInLength));
        if (fadeOutLength > 0) g = std::min (g, float (to - silenceAfter - p) / float (fadeOutLength));
        return std::clamp (g, 0.0f, 1.0f) * tone (p);
    };
}

double worstAgainstTone (const std::vector<float>& out, std::int64_t from, std::int64_t a, std::int64_t b, std::int64_t* where = nullptr)
{
    double worst = 0.0;
    for (auto p = a; p < b; ++p)
    {
        const double d = std::abs (double (out[std::size_t (p - from)]) - double (tone (p)));
        if (d > worst)
        {
            worst = d;
            if (where != nullptr) *where = p;
        }
    }
    return worst;
}

double rmsOf (const float* x, int n)
{
    double e = 0.0;
    for (int i = 0; i < n; ++i) e += double (x[i]) * double (x[i]);
    return std::sqrt (e / double (n));
}

/** The lowest level of out (per period of the tone) against the tone's over [a, b). */
double lowestLevel (const std::vector<float>& out, std::int64_t from, std::int64_t a, std::int64_t b, double* lowestAt = nullptr)
{
    const int w = int (rate / 220.0);
    std::vector<float> in ((std::size_t) w);
    double lowest = 1.0e9;
    for (auto p = a; p + w <= b; p += 16)
    {
        for (int i = 0; i < w; ++i) in[std::size_t (i)] = tone (p + i);
        const double r = rmsOf (out.data() + (p - from), w) / rmsOf (in.data(), w);
        if (r < lowest)
        {
            lowest = r;
            if (lowestAt != nullptr) *lowestAt = double (p) / rate;
        }
    }
    return lowest;
}

void shiftAllNotes (Engine& engine, float semitones)
{
    const auto id = engine.document().tracks.front().id;
    engine.session().perform ("Shift", [&] (Document& d)
    {
        for (auto& n : d.findTrack (id)->notes) n.pitchShift = semitones;
        return RenderRanges().addTrack (id);
    });
}

/** Plays [a, b) unedited and edited and checks the seams: unedited = the input, edited without a dip. */
void checkSeamless (Engine& engine, Host& host, std::int64_t a, std::int64_t b, const char* what)
{
    for (const bool offline : { false, true })
    {
        std::int64_t where = 0;
        const auto out = host.play (a, b, tone, offline);
        host.stop();
        const double worst = worstAgainstTone (out, a, a, b, &where);
        std::printf ("    %s, unedited (%s): worst difference to the input %.6f at %.4f s\n", what, offline ? "offline" : "realtime", worst,
                     double (where) / rate);
        CHECK (worst < 1.0e-4);
    }
    shiftAllNotes (engine, 2.0f);
    CHECK (settle (engine));
    const auto out = host.play (a, b, tone, true);
    host.stop();
    double lowestAt = 0.0;
    // (inside the material: away from the cover ramps at its ends)
    const double lowest = lowestLevel (out, a, a + at (0.05), b - at (0.05), &lowestAt);
    std::printf ("    %s, edited: lowest level %.3f of the input's at %.4f s\n", what, lowest, lowestAt);
    CHECK (lowest > 0.7);
    shiftAllNotes (engine, 0.0f);
    CHECK (settle (engine));
}
} // namespace

VM_TEST ("pass seams: passes that meet or overlap inside one sustained note play it without a gap")
{
    // a whole pass, then a second one over part of it (overlapping, then one that starts where an earlier one ended)
    Engine engine (hostedOptions());
    Host host (engine);
    CHECK (host.transfer (at (0.5), at (2.5), tone));
    CHECK (host.transfer (at (1.2), at (1.7), tone));
    const auto* extra = engine.session().trackExtra (engine.document().tracks.front().id);
    CHECK (extra != nullptr && extra->material.size() == 1);
    checkSeamless (engine, host, at (0.6), at (2.4), "overlapping passes");

    Engine meeting (hostedOptions());
    Host host2 (meeting);
    CHECK (host2.transfer (at (0.5), at (1.5), tone));
    CHECK (host2.transfer (at (1.5), at (2.5), tone));
    const auto* extra2 = meeting.session().trackExtra (meeting.document().tracks.front().id);
    CHECK (extra2 != nullptr && extra2->material.size() == 1);
    checkSeamless (meeting, host2, at (0.6), at (2.4), "passes that meet");
}

VM_TEST ("pass seams: a pass that the host ends with a fade and silence over earlier material leaves no hole (R3-03)")
{
    // R3-03 in Logic: bypass switched on in the middle of a take: the input fades out over ~18 ms, then a block of
    // digital silence (~24 ms) is recorded before the host stops calling. The earlier pass has the same audio there.
    Engine engine (hostedOptions());
    Host host (engine);
    CHECK (host.transfer (at (0.5), at (2.5), tone));
    const auto passEnd = at (1.7);
    CHECK (host.transfer (at (1.2), passEnd, hostFaded (at (1.2), passEnd, 800, 1060)));
    {
        const auto& t = engine.document().tracks.front();
        const auto* extra = engine.session().trackExtra (t.id);
        CHECK (extra != nullptr && extra->material.size() == 1);
        // the merged audio holds the earlier pass's tone where the later one faded out
        const auto& x = t.audio->channels[0];
        double worst = 0.0;
        for (auto p = passEnd - 2000; p < passEnd + 200; ++p)
            worst = std::max (worst, double (std::abs (x[std::size_t (p - at (t.offset))] - tone (p))));
        std::printf ("    merged audio around the faded end of the later pass: worst difference to the tone %.6f\n", worst);
        CHECK (worst < 1.0e-5);
    }
    checkSeamless (engine, host, at (0.6), at (2.4), "faded end");

    // the same at the start of a pass (the host fades in when the bypass is switched off again)
    Engine starting (hostedOptions());
    Host host2 (starting);
    CHECK (host2.transfer (at (0.5), at (2.5), tone));
    CHECK (host2.transfer (at (1.2), at (1.7), hostFaded (at (1.2), at (1.7), 0, 0, 600, 300)));
    checkSeamless (starting, host2, at (0.6), at (2.4), "faded start");
}

VM_TEST ("pass seams: a later pass of other audio still replaces the earlier one up to its end")
{
    // Only a faded copy of the earlier audio is left out: other audio that fades out replaces the earlier pass.
    Engine engine (hostedOptions());
    Host host (engine);
    CHECK (host.transfer (at (0.5), at (2.5), tone));
    const auto other = [] (std::int64_t p) { return signalAt (5, p); };
    const auto passEnd = at (1.7);
    const auto faded = [&] (std::int64_t p)
    {
        if (p >= passEnd - 1060) return 0.0f;
        return std::min (1.0f, float (passEnd - 1060 - p) / 800.0f) * other (p);
    };
    CHECK (host.transfer (at (1.2), passEnd, faded));
    const auto& t = engine.document().tracks.front();
    const auto& x = t.audio->channels[0];
    double worst = 0.0;
    for (auto p = at (1.25); p < passEnd; ++p) worst = std::max (worst, double (std::abs (x[std::size_t (p - at (t.offset))] - faded (p))));
    std::printf ("    other audio: worst difference of the merged audio to the later pass %.6f\n", worst);
    CHECK (worst < 1.0e-6);
}

VM_TEST ("pass seams: the hand-over at the start of the material plays the input where the host faded the transfer in (R3-05)")
{
    // R3-05 in Logic: the first samples a take records follow a short fade-in of the host's playback start; replayed,
    // the host plays its audio unfaded there. Unedited, the output is the input from the first sample on.
    Engine engine (hostedOptions());
    Host host (engine);
    const auto start = at (0.5);
    CHECK (host.transfer (start, at (2.0), hostFaded (start, at (2.0), 0, 0, 140, 0)));
    for (const bool offline : { false, true })
    {
        std::int64_t where = 0;
        const auto out = host.play (at (0.2), at (1.0), tone, offline);
        host.stop();
        const double worst = worstAgainstTone (out, at (0.2), at (0.2), at (1.0), &where);
        std::printf ("    %s: worst difference to the input %.6f at %+.2f ms from the start of the material\n", offline ? "offline" : "realtime",
                     worst, 1000.0 * double (where - start) / rate);
        CHECK (worst < 1.0e-4);
    }
}
