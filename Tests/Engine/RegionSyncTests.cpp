// R1-11: the host's region moves after a transfer. Coverage is trimmed to audible material plus what notes need,
// and the audio thread passes the input through where it no longer matches the transferred audio.
#include "EngineTestKit.h"
#include "Engine/AudioFileIO.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <random>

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
    std::vector<std::vector<float>> play (std::int64_t from, std::int64_t to, const std::function<float (std::int64_t)>& input,
                                          bool offline = false)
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
            engine.process (buffer, &h, offline);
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

/** A transferred take: a melody of 1.5 s (or the given audio), then 2 s of the silence a host renders after the
    region. Every note is edited (+2 semitones), so the edited audio differs from the input everywhere. */
struct Take
{
    explicit Take (std::shared_ptr<AudioData> audio = makeAudio (1.5, rate, 1, 2)) : melody (std::move (audio)) {}

    Engine engine { hostedOptions() };
    RegionHost host { engine };
    std::shared_ptr<AudioData> melody;
    TrackId id = 0;

    float original (std::int64_t p) const
    {
        return p >= 0 && p < (std::int64_t) melody->numFrames() ? melody->channels[0][std::size_t (p)] : 0.0f;
    }
    std::function<float (std::int64_t)> shifted (double seconds, float gain = 1.0f) const
    {
        return [this, by = at (seconds), gain] (std::int64_t p) { return gain * original (p - by); };
    }

    std::int64_t length() const { return (std::int64_t) melody->numFrames() + at (2.0); }
    bool record()
    {
        engine.setTransferArmed (true);
        host.play (0, length(), shifted (0.0));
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

/** The melody as a microphone records it: room tone at -66 dBFS throughout, breaths and sibilants (high-passed
    noise bursts) in every other gap between the tones and at their starts. The bursts' high frequencies no longer
    correlate when the host's audio is off by a sample; the quiet gaps are where a little noise added to the
    host's audio outweighs what was recorded. */
std::shared_ptr<AudioData> breathyMelody()
{
    auto a = makeAudio (1.5, rate, 1, 2);
    auto& x = a->channels[0];
    std::mt19937 random (7);
    std::uniform_real_distribution<float> white (-1.0f, 1.0f);
    std::normal_distribution<float> room (0.0f, 0.0005f);
    float previous = 0.0f;
    for (std::size_t i = 0; i < x.size(); ++i)
    {
        const double t = double (i) / rate;
        const double local = std::fmod (t, 0.42); // tones of 0.34 s every 0.42 s (see makeAudio)
        const bool breath = int (t / 0.42) % 2 == 0;
        const float w = white (random);
        const float hiss = 0.5f * (w - previous);
        previous = w;
        x[i] += room (random);
        if (breath && local >= 0.345 && local < 0.415) x[i] += 0.15f * hiss; // a breath or an "s" before the next tone
        else if (local < 0.03) x[i] += 0.08f * hiss;                          // a consonant at its start
    }
    return a;
}

/** input(p) for p in [0, length) as a function of the timeline (0 elsewhere). */
std::function<float (std::int64_t)> sampled (std::vector<float> input)
{
    return [v = std::make_shared<const std::vector<float>> (std::move (input))] (std::int64_t p)
    {
        return p >= 0 && p < (std::int64_t) v->size() ? (*v)[std::size_t (p)] : 0.0f;
    };
}

/** What a host may do to the region's audio on replay without it being other audio. */
std::vector<std::pair<const char*, std::vector<float>>> harmlessChanges (const std::vector<float>& x)
{
    std::vector<std::pair<const char*, std::vector<float>>> out;
    auto delayed = x; // one sample late (latency compensation, a rounding host)
    delayed.insert (delayed.begin(), 0.0f);
    delayed.pop_back();
    out.emplace_back ("delayed by a sample", std::move (delayed));

    // uncorrelated noise at -60 dBFS RMS in the mix the plugin judges (an analogue-emulation strip before
    // VibeMelo; the hosts in these tests play the right channel at half level: the mix is at 0.75)
    auto noisy = x;
    std::mt19937 random (11);
    std::normal_distribution<float> gauss (0.0f, 0.001f / 0.75f);
    for (auto& v : noisy) v += gauss (random);
    out.emplace_back ("noise at -60 dBFS", std::move (noisy));

    auto highPassed = x; // one-pole high-pass at 150 Hz (a low cut before VibeMelo)
    const double c = 1.0 - std::exp (-2.0 * 3.141592653589793 * 150.0 / rate);
    double low = 0.0;
    for (auto& v : highPassed)
    {
        low += c * (double (v) - low);
        v = float (double (v) - low);
    }
    out.emplace_back ("high-passed at 150 Hz", std::move (highPassed));
    return out;
}

/** Path of the real vocal test recording ("" if there is none; it is not part of the repository). */
std::string vocalPath()
{
    std::vector<std::string> candidates;
    if (const char* p = std::getenv ("VIBEMELO_TEST_VOCAL")) candidates.push_back (p);
    if (const char* tool = std::getenv ("TOOL")) candidates.push_back (std::string (tool) + "/testdata/vocal.wav");
    if (const char* home = std::getenv ("HOME")) candidates.push_back (std::string (home) + "/.cache/vibemelo/testdata/vocal.wav");
    for (const auto& c : candidates)
        if (juce::File::isAbsolutePath (c) && juce::File (c).existsAsFile()) return c;
    return {};
}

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
    for (const float gain : { 1.0f, 0.25f, 3.0f, 0.03f }) // region gain, a fader before the plugin, a pre-FX gain plugin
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

/** The take's audio as the host plays it with `change` applied, and checks that this is the same audio: no
    mismatch, and the output is exactly that with the check off (the edits where the take is covered). */
void checkHarmless (Take& take)
{
    std::vector<float> x ((std::size_t) take.length());
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = take.original ((std::int64_t) i);
    for (auto& [name, changed] : harmlessChanges (x))
    {
        const auto input = sampled (changed);
        take.engine.setHostMatchCheck (false);
        const auto unchecked = take.host.play (0, take.length(), input);
        take.engine.setHostMatchCheck (true);
        const auto mismatches = take.engine.hostMismatch().serial;
        const auto checked = take.host.play (0, take.length(), input);
        const bool same = take.engine.hostMismatch().serial == mismatches && checked[0] == unchecked[0] && checked[1] == unchecked[1];
        if (! same) std::printf ("    judged as other audio: %s\n", name);
        CHECK (same);
    }
}

/** Seconds of the samples [a, b) of out that are not exactly what the host played with the check off, counting
    only where the input is louder than -40 dBFS (the room tone between phrases may pass through until the next one). */
double uneditedSeconds (const std::vector<float>& out, const std::vector<float>& unchecked, const std::vector<float>& input, std::int64_t a,
                        std::int64_t b)
{
    std::int64_t n = 0;
    for (auto p = a; p < b; ++p)
        if (std::abs (input[std::size_t (p)]) > 0.01f && out[std::size_t (p)] != unchecked[std::size_t (p)]) ++n;
    return double (n) / rate;
}

/** For each harmless change: once the input passes through after a move, the edits come back for the audio in
    place with that change (R3-06): in one playback where the take's first part (up to `split`) is moved by 0.21 s
    and the rest is in place (a comped take), and on the playback after the region was moved away and back. */
void checkReturnsAfterMove (Take& take, std::int64_t split)
{
    std::vector<float> x ((std::size_t) take.length());
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = take.original ((std::int64_t) i);
    const auto end = (std::int64_t) take.melody->numFrames();
    for (auto& [name, changed] : harmlessChanges (x))
    {
        const auto input = sampled (changed);
        take.engine.setHostMatchCheck (false);
        const auto unchecked = take.host.play (0, take.length(), input);
        take.engine.setHostMatchCheck (true);

        take.engine.prepare (rate, blockSize); // (forget the verdicts)
        auto before = take.engine.hostMismatch().serial;
        const auto comped = [&] (std::int64_t p) { return p < split ? take.original (p - at (0.21)) : input (p); };
        const auto out = take.host.play (0, take.length(), comped);
        const bool found = take.engine.hostMismatch().serial > before;
        const double afterMoved = uneditedSeconds (out[0], unchecked[0], changed, split, end);

        take.engine.prepare (rate, blockSize);
        before = take.engine.hostMismatch().serial;
        take.host.play (0, take.length(), take.shifted (2.0));
        const bool foundAway = take.engine.hostMismatch().serial > before;
        const auto back = take.host.play (0, take.length(), input);
        const double moved = uneditedSeconds (back[0], unchecked[0], changed, 0, end);
        std::printf ("    %s: unedited sound in place after the moved part %.3f s, after moving back %.3f s\n", name, afterMoved, moved);
        CHECK (found && foundAway);
        // (the edits come back after 80 ms of the same audio: a little more where a note starts with a glide)
        CHECK (afterMoved < 0.2);
        CHECK (moved < 0.2);
    }
}

/** The take played with its polarity flipped is other audio: reported, and passed through after the detection
    (a moved sustained vowel correlates with the original by about cos(phase), so |correlation| would call
    stretches of a moved region the same audio). */
void checkPolarityFlipPassesThrough (Take& take)
{
    take.engine.prepare (rate, blockSize); // (forget the verdicts)
    const auto before = take.engine.hostMismatch().serial;
    const auto flipped = take.shifted (0.0, -1.0f);
    const auto out = take.host.play (0, take.length(), flipped);
    CHECK (take.engine.hostMismatch().serial > before);
    std::size_t through = 0, loud = 0; // (all but the first windows of the detection)
    for (auto p = at (0.1); p < (std::int64_t) take.melody->numFrames(); ++p)
        if (std::abs (flipped (p)) > 0.01f)
        {
            ++loud;
            if (out[0][std::size_t (p)] == flipped (p)) ++through;
        }
    std::printf ("    polarity flipped: %.1f %% passes through\n", loud > 0 ? 100.0 * double (through) / double (loud) : 0.0);
    CHECK (loud > 0 && double (through) >= 0.98 * double (loud));
}

VM_TEST ("region sync: a sample of delay, a little noise or a low cut are the same audio, a move or a polarity flip is not")
{
    Take take (breathyMelody());
    CHECK (take.record());
    if (take.id == 0) return;
    checkHarmless (take);

    // the region moved by a fraction of a note is still other audio
    const auto before = take.engine.hostMismatch().serial;
    const auto nudged = take.shifted (0.21);
    const auto out = take.host.play (0, at (1.8), nudged);
    CHECK (take.engine.hostMismatch().serial == before + 1);
    CHECK (worstOver (out[0], 0, at (0.1), at (1.79), nudged) == 0.0);
    checkPolarityFlipPassesThrough (take);
}

VM_TEST ("region sync: after a move, the edits come back for audio in place with a sample of delay, a little noise or a low cut (R3-06)")
{
    Take take (breathyMelody());
    CHECK (take.record());
    if (take.id == 0) return;
    checkReturnsAfterMove (take, at (0.84));
}

VM_TEST ("region sync: the real vocal replayed with small changes is the same audio, moved it is not (needs the test vocal)")
{
    const auto path = vocalPath();
    if (path.empty())
    {
        std::printf ("    skipped: no test vocal\n");
        return;
    }
    juce::String error;
    const auto file = loadAudioFile (juce::File (path), error);
    CHECK (file != nullptr && file->sampleRate == rate);
    if (file == nullptr || file->sampleRate != rate) return;
    // 8 s of singing, mixed to mono
    auto audio = std::make_shared<AudioData>();
    audio->sampleRate = rate;
    const auto frames = std::min<std::size_t> (file->numFrames(), (std::size_t) at (24.0));
    audio->channels.assign (1, std::vector<float> (frames, 0.0f));
    for (const auto& ch : file->channels)
        for (std::size_t i = 0; i < frames; ++i) audio->channels[0][i] += ch[i] / float (file->channels.size());

    Take take (audio);
    CHECK (take.record());
    if (take.id == 0) return;
    checkHarmless (take);

    const auto before = take.engine.hostMismatch().serial;
    const auto out = take.host.play (0, take.length(), take.shifted (0.21));
    CHECK (take.engine.hostMismatch().serial > before);
    std::size_t through = 0, loud = 0; // most of the singing passes through
    for (auto p = at (0.5); p < (std::int64_t) frames; ++p)
        if (std::abs (take.original (p - at (0.21))) > 0.01f)
        {
            ++loud;
            if (out[0][std::size_t (p)] == take.original (p - at (0.21))) ++through;
        }
    std::printf ("    moved by 0.21 s: %.1f %% of the singing passes through\n", loud > 0 ? 100.0 * double (through) / double (loud) : 0.0);
    CHECK (loud > 0 && double (through) > 0.8 * double (loud));
    checkPolarityFlipPassesThrough (take);
    checkReturnsAfterMove (take, at (5.9));

    // The phrase at 3.9-5.9 s moved 0.4 s later into the breath gap after it (5.95-6.55 s): digital silence where
    // it was, the rest of the take in place. The moved phrase passes through, it does not play the old place's edits.
    const auto a = at (3.9), b = at (5.9), by = at (0.4);
    const auto phraseMoved = [&] (std::int64_t p)
    {
        if (p >= a && p < a + by) return 0.0f;
        if (p >= a + by && p < b + by) return take.original (p - by);
        return take.original (p);
    };
    take.engine.prepare (rate, blockSize); // (forget the verdicts)
    const auto moved = take.host.play (0, take.length(), phraseMoved);
    through = loud = 0;
    for (auto p = a + by; p < b + by; ++p)
        if (std::abs (phraseMoved (p)) > 0.01f)
        {
            ++loud;
            if (moved[0][std::size_t (p)] == phraseMoved (p)) ++through;
        }
    std::printf ("    a phrase moved into a gap: %.1f %% of it passes through\n", loud > 0 ? 100.0 * double (through) / double (loud) : 0.0);
    CHECK (loud > 0 && double (through) >= 0.9 * double (loud));
}

VM_TEST ("region sync: a playback that starts in the unmoved part of a partly moved range plays the edits at once")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    const auto edited = take.rendered (0, at (1.5));
    // the first two tones in place, the rest moved by 0.21 s (a comped take split into two regions)
    const auto split = at (0.84);
    const auto partly = [&] (std::int64_t p) { return p < split ? take.original (p) : take.original (p - at (0.21)); };
    take.host.play (0, at (1.8), partly);
    const auto before = take.engine.hostMismatch().serial;
    CHECK (before > 0);
    const auto out = take.host.play (at (0.1), at (0.4), partly);
    // (after the fade-in of a playback start)
    CHECK (worstOver (out[0], at (0.1), at (0.1) + 256, at (0.4), [&] (std::int64_t p) { return edited[std::size_t (p)]; }) < 1.0e-6);
    // and one that starts in the moved part passes through at once
    const auto moved = take.host.play (at (1.1), at (1.4), partly);
    CHECK (worstOver (moved[0], at (1.1), at (1.1), at (1.4), partly) == 0.0);
}

VM_TEST ("region sync: a place is reported until the user acknowledges it, also when no editor was open, and only once")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    CHECK (! take.engine.pendingHostMismatch().has_value());

    // found while no editor polled: still reported when one asks later
    const auto away = take.shifted (2.0);
    take.host.play (0, at (1.5), away);
    auto pending = take.engine.pendingHostMismatch();
    CHECK (pending.has_value() && *pending < 0.1);
    CHECK (take.engine.pendingHostMismatch().has_value()); // asking does not acknowledge
    take.engine.acknowledgeHostMismatch();
    CHECK (! take.engine.pendingHostMismatch().has_value());

    // found again at the same place (the verdicts were forgotten): not reported again
    take.engine.prepare (rate, blockSize);
    const auto serial = take.engine.hostMismatch().serial;
    take.host.play (0, at (1.0), away);
    CHECK (take.engine.hostMismatch().serial == serial + 1);
    CHECK (! take.engine.pendingHostMismatch().has_value());

    // another place is
    take.engine.prepare (rate, blockSize);
    take.host.play (at (1.2), at (1.5), away);
    pending = take.engine.pendingHostMismatch();
    CHECK (pending.has_value() && *pending > 1.1);

    // nothing is reported while the check is off; switched on again, acknowledged places count afresh
    take.engine.setHostMatchCheck (false);
    CHECK (! take.engine.pendingHostMismatch().has_value());
    take.engine.setHostMatchCheck (true);
    take.host.play (0, at (1.0), away);
    pending = take.engine.pendingHostMismatch();
    CHECK (pending.has_value() && *pending < 0.1);
}

VM_TEST ("region sync: a place found again while another is pending is not lost, and both are acknowledged")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    const auto away = take.shifted (2.0);

    take.host.play (0, at (1.0), away); // place A (the start)
    auto pending = take.engine.pendingHostMismatch();
    CHECK (pending.has_value() && *pending < 0.1);
    take.engine.prepare (rate, blockSize);
    take.host.play (at (1.2), at (1.5), away); // place B, more than a second later
    pending = take.engine.pendingHostMismatch();
    CHECK (pending.has_value() && *pending > 1.1);
    take.engine.prepare (rate, blockSize);
    take.host.play (0, at (1.0), away); // A again: the latest, shown
    pending = take.engine.pendingHostMismatch();
    CHECK (pending.has_value() && *pending < 0.1);

    take.engine.acknowledgeHostMismatch();
    CHECK (! take.engine.pendingHostMismatch().has_value());
    // B was acknowledged too: found again, it is not reported
    take.engine.prepare (rate, blockSize);
    const auto serial = take.engine.hostMismatch().serial;
    take.host.play (at (1.2), at (1.5), away);
    CHECK (take.engine.hostMismatch().serial == serial + 1);
    CHECK (! take.engine.pendingHostMismatch().has_value());
}

VM_TEST ("region sync: a mismatch not yet polled when a project is loaded is not reported for the new project")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    const auto serial = take.engine.hostMismatch().serial;
    take.host.play (0, at (1.0), take.shifted (2.0)); // nobody polls (no editor open)
    CHECK (take.engine.hostMismatch().serial == serial + 1);
    take.engine.newProject();
    CHECK (! take.engine.pendingHostMismatch().has_value());

    // nor one from before "Play Edits Anyway" when the check is switched on again
    Take other;
    CHECK (other.record());
    if (other.id == 0) return;
    other.host.play (0, at (1.0), other.shifted (2.0)); // not polled
    other.engine.setHostMatchCheck (false);
    other.engine.setHostMatchCheck (true);
    CHECK (! other.engine.pendingHostMismatch().has_value());
}

VM_TEST ("region sync: an offline bounce that ends inside the material reports nothing, a moved region still is (R2-04)")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    const auto edited = take.rendered (0, at (1.5));

    // A bounce of 0-0.9 s with the audio tail: the host cuts the region at the end of the range and renders on.
    const auto end = at (0.9);
    const auto bounced = [&] (std::int64_t p) { return p < end ? take.original (p) : 0.0f; };
    auto before = take.engine.hostMismatch().serial;
    auto out = take.host.play (0, at (2.0), bounced, true);
    CHECK (take.engine.hostMismatch().serial == before);
    CHECK (! take.engine.pendingHostMismatch().has_value());
    CHECK (worstOver (out[0], 0, at (0.05), end - 256, [&] (std::int64_t p) { return edited[std::size_t (p)]; }) < 1.0e-6);
    CHECK (worstOver (out[0], 0, end + at (0.05), at (2.0), bounced) == 0.0); // the tail: the input (silence)

    // no verdict was kept: a playback from there plays the edits at once (after the fade-in of a playback start)
    const auto from = at (0.92);
    out = take.host.play (from, at (1.45), take.shifted (0.0));
    CHECK (worstOver (out[0], from, from + 256, at (1.45), [&] (std::int64_t p) { return edited[std::size_t (p)]; }) < 1.0e-6);
    CHECK (take.engine.hostMismatch().serial == before);

    // a bounce that starts in the silence the host plays there is other audio (it did not go on from the transfer)
    before = take.engine.hostMismatch().serial;
    take.host.play (at (1.0), at (1.5), bounced, true);
    CHECK (take.engine.hostMismatch().serial == before + 1);

    // a moved region is found in an offline bounce too
    Take moved;
    CHECK (moved.record());
    if (moved.id == 0) return;
    before = moved.engine.hostMismatch().serial;
    const auto away = moved.shifted (2.0);
    out = moved.host.play (0, at (3.5), away, true);
    CHECK (moved.engine.hostMismatch().serial == before + 1);
    CHECK (worstOver (out[0], 0, at (0.06), at (3.49), away) == 0.0);

    // in realtime, a region cut short in the host is news
    Take cut;
    CHECK (cut.record());
    if (cut.id == 0) return;
    before = cut.engine.hostMismatch().serial;
    cut.host.play (0, at (1.5), [&] (std::int64_t p) { return p < end ? cut.original (p) : 0.0f; });
    CHECK (cut.engine.hostMismatch().serial == before + 1);
    CHECK (std::abs (cut.engine.hostMismatch().atSeconds - 0.9) < 0.05);
}

VM_TEST ("region sync: edits played anyway meet a moved region without a gap where the transfer recorded silence (R2-02)")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    // the material ends 50 ms after the last sound (1.5 s): recorded silence the edits play
    const auto* extra = take.engine.session().trackExtra (take.id);
    CHECK (extra != nullptr && ! extra->material.empty() && extra->material.back().end > 1.54);

    // moved by +1 s (the host plays its second tone at 1.5-1.76 s), then "Play Edits Anyway"
    const auto movedInput = take.shifted (1.0);
    take.host.play (0, at (2.5), movedInput);
    take.engine.setHostMatchCheck (false);
    const auto out = take.host.play (0, at (2.5), movedInput);

    // the edits play where they were transferred ...
    const auto edited = take.rendered (0, at (1.5));
    CHECK (worstOver (out[0], 0, at (0.05), at (0.33), [&] (std::int64_t p) { return edited[std::size_t (p)]; }) < 1.0e-6);
    // ... and the host's audio from where they end: no hole of silence, a crossfade of 5 ms once the edits' last
    // sound (a renderer crossfade after 1.5 s) has stopped
    CHECK (worstOver (out[0], 0, at (1.51), at (2.5) - blockSize, movedInput) == 0.0);
    int longest = 0, run = 0;
    for (auto p = at (1.45); p < at (1.7); ++p) // (the host plays a tone throughout)
    {
        run = std::abs (out[0][std::size_t (p)]) < 1.0e-4f ? run + 1 : 0;
        longest = std::max (longest, run);
    }
    std::printf ("    longest silence under the host's sound at the end of the edits: %d samples\n", longest);
    CHECK (longest < 64);

    // with the check on, the host's sound there is heard at once as well
    take.engine.setHostMatchCheck (true);
    const auto checked = take.host.play (at (1.4), at (2.0), movedInput);
    CHECK (worstOver (checked[0], at (1.4), at (1.51), at (2.0) - blockSize, movedInput) == 0.0);
}

namespace
{
/** A take of `lead` seconds of digital silence before the melody (a region that starts after the playback). */
std::shared_ptr<AudioData> leadIn (double lead, int tag = 2)
{
    auto a = makeAudio (1.5, rate, 1, tag);
    auto& x = a->channels[0];
    x.insert (x.begin(), std::size_t (at (lead)), 0.0f);
    return a;
}
} // namespace

VM_TEST ("region sync: a region moved far away (the host never calls the plugin at its old place) is found where it plays (R2-01)")
{
    Take take (leadIn (0.3));
    CHECK (take.record());
    if (take.id == 0) return;

    // As Logic does: the plugin is called only from half a second before the moved region (6.3 s) on.
    auto before = take.engine.hostMismatch().serial;
    const auto far = take.shifted (6.0);
    auto out = take.host.play (at (5.8), at (8.5), far);
    CHECK (take.engine.hostMismatch().serial == before + 1); // once, not for each tone
    CHECK (std::abs (take.engine.hostMismatch().atSeconds - 0.3) < 0.01);
    CHECK (std::abs (take.engine.hostMismatch().heardAtSeconds - 6.3) < 0.01);
    CHECK (worstOver (out[0], at (5.8), at (5.8), at (8.5), far) == 0.0); // (dry, outside the coverage)
    auto pending = take.engine.pendingHostMismatchPlace();
    CHECK (pending.has_value() && std::abs (pending->atSeconds - 0.3) < 0.01 && std::abs (pending->heardAtSeconds - 6.3) < 0.01);

    // acknowledged, it is not shown again on the next playback, also not one that starts in the middle of it
    take.engine.acknowledgeHostMismatch();
    take.host.play (at (5.8), at (8.5), far);
    take.host.play (at (6.9), at (8.5), far);
    CHECK (! take.engine.pendingHostMismatch().has_value());

    // other audio there is no news, nor a region in place that starts before its material
    Take other (leadIn (0.3));
    CHECK (other.record());
    if (other.id == 0) return;
    const auto otherMelody = leadIn (0.3, 5);
    before = other.engine.hostMismatch().serial;
    other.host.play (at (5.8), at (8.5), [&] (std::int64_t p)
    {
        const auto q = p - at (6.0);
        return q >= 0 && q < (std::int64_t) otherMelody->numFrames() ? otherMelody->channels[0][std::size_t (q)] : 0.0f;
    });
    other.host.play (0, other.length(), other.shifted (0.0));
    CHECK (other.engine.hostMismatch().serial == before);

    // a host that calls the plugin at the old place too reports the move there, once
    Take everywhere (leadIn (0.3));
    CHECK (everywhere.record());
    if (everywhere.id == 0) return;
    before = everywhere.engine.hostMismatch().serial;
    everywhere.host.play (0, at (8.5), everywhere.shifted (6.0));
    CHECK (everywhere.engine.hostMismatch().serial == before + 1);
    CHECK (everywhere.engine.hostMismatch().heardAtSeconds < 0.0);
}

VM_TEST ("region sync: loud transferred audio next to a near-silent host is other audio, both quiet is nothing (R2-01)")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    // the region moved away, a plugin before VibeMelo adds noise at -80 dBFS (no digital silence)
    std::mt19937 random (3);
    std::normal_distribution<float> gauss (0.0f, 1.0e-4f);
    std::vector<float> noise ((std::size_t) at (1.5));
    for (auto& v : noise) v = gauss (random);
    const auto hiss = sampled (noise);
    const auto before = take.engine.hostMismatch().serial;
    const auto out = take.host.play (0, at (1.5), hiss);
    CHECK (take.engine.hostMismatch().serial == before + 1);
    CHECK (worstOver (out[0], 0, at (0.1), at (1.49), hiss) == 0.0);

    // where the transfer is quiet too (its silent tail; the gaps between tones) nothing is judged: the edits play
    Take quiet;
    CHECK (quiet.record());
    if (quiet.id == 0) return;
    const auto edited = quiet.rendered (0, at (1.5));
    const auto beforeQuiet = quiet.engine.hostMismatch().serial;
    const auto withHiss = [&] (std::int64_t p) { return quiet.original (p) + 0.001f * hiss (p); }; // -140 dBFS
    const auto played = quiet.host.play (0, at (1.5), withHiss);
    CHECK (quiet.engine.hostMismatch().serial == beforeQuiet);
    CHECK (worstOver (played[0], 0, at (0.05), at (0.33), [&] (std::int64_t p) { return edited[std::size_t (p)]; }) < 1.0e-6);
}

namespace
{
/** Regions joined: each is a melody (makeAudio with its tag) after `lead` seconds of near-silence (noise below
    -86 dBFS, the same in each), with `first` seconds of digital silence before the first and `gap` seconds
    between them. */
std::shared_ptr<AudioData> joined (const std::vector<int>& tags, double gap, double lead = 0.0, double first = 0.0)
{
    auto out = makeAudio (0.0, rate, 1, 2);
    auto& x = out->channels[0];
    for (const auto tag : tags)
    {
        x.insert (x.end(), std::size_t (at (x.empty() ? first : gap)), 0.0f);
        std::mt19937 random (5);
        std::uniform_real_distribution<float> noise (-5.0e-5f, 5.0e-5f); // peaks below -86 dBFS: no material
        for (auto i = at (lead); i > 0; --i) x.push_back (noise (random));
        const auto melody = makeAudio (1.5, rate, 1, tag);
        x.insert (x.end(), melody->channels[0].begin(), melody->channels[0].end());
    }
    return out;
}
} // namespace

VM_TEST ("region sync: a bounce's silent tail that runs on past the next transferred region reports nothing (R2-04)")
{
    // two regions (0-1.5 s and 2.5-4 s, two coverage ranges), a bounce of 0-0.9 s whose tail runs to 4.5 s
    Take take (joined ({ 2, 3 }, 1.0));
    CHECK (take.record());
    if (take.id == 0) return;
    const auto end = at (0.9);
    const auto bounced = [&] (std::int64_t p) { return p < end ? take.original (p) : 0.0f; };
    auto before = take.engine.hostMismatch().serial;
    const auto out = take.host.play (0, at (4.5), bounced, true);
    CHECK (take.engine.hostMismatch().serial == before);
    CHECK (! take.engine.pendingHostMismatch().has_value());
    CHECK (worstOver (out[0], 0, end + at (0.05), at (4.5), bounced) == 0.0); // the tail: the input (silence)

    // a bounce that starts in the second region's silent place (no render going on from the transfer) is news
    before = take.engine.hostMismatch().serial;
    take.host.play (at (2.4), at (3.5), bounced, true);
    CHECK (take.engine.hostMismatch().serial == before + 1);
}

VM_TEST ("region sync: identical copies in place that start with near-silence are not taken for moved regions (R2-01)")
{
    // the same region twice (0.3 s at -90 dBFS before the melody), 0.2 s and 1 s of digital silence before each
    Take take (joined ({ 2, 2 }, 1.0, 0.3, 0.2));
    CHECK (take.record());
    if (take.id == 0) return;
    const auto before = take.engine.hostMismatch().serial;
    take.host.play (0, take.length(), take.shifted (0.0));
    take.host.play (0, take.length(), take.shifted (0.0));
    CHECK (take.engine.hostMismatch().serial == before);
    CHECK (! take.engine.pendingHostMismatch().has_value());

    // a region moved far away (2.2 s to 8.2 s) is still found where it plays, also next to one in place (Logic:
    // the plugin is called only near regions)
    Take moved (joined ({ 2, 3 }, 0.5, 0.0, 0.2));
    CHECK (moved.record());
    if (moved.id == 0) return;
    const auto second = at (2.2);
    const auto far = [&] (std::int64_t p)
    {
        if (p < second) return moved.original (p);
        const auto q = p - at (6.0);
        return q >= second ? moved.original (q) : 0.0f;
    };
    moved.host.play (0, at (2.0), far);
    moved.host.play (at (7.7), at (10.0), far);
    const auto found = moved.engine.pendingHostMismatchPlace();
    CHECK (found.has_value() && std::abs (found->atSeconds - 2.2) < 0.05 && std::abs (found->heardAtSeconds - 8.2) < 0.05);
}

VM_TEST ("region sync: a place heard elsewhere and then found to differ in place shows the newer report")
{
    Take take (leadIn (0.3));
    CHECK (take.record());
    if (take.id == 0) return;
    take.host.play (at (5.8), at (8.5), take.shifted (6.0)); // moved far away: heard at 6.3 s
    auto pending = take.engine.pendingHostMismatchPlace();
    CHECK (pending.has_value() && pending->heardAtSeconds > 6.0);
    take.host.play (0, at (2.5), take.shifted (0.2)); // moved back over its old place: other audio there
    pending = take.engine.pendingHostMismatchPlace();
    CHECK (pending.has_value() && std::abs (pending->atSeconds - 0.3) < 1.0 && pending->heardAtSeconds < 0.0);
}

namespace
{
/** The take as a host plays it time-stretched by `factor` from its start (linear interpolation), e.g. a host's
    elastic audio switched on for the track without moving anything (R3-06: about 0.4 % longer). */
std::function<float (std::int64_t)> stretched (const Take& take, double factor)
{
    return [&take, factor] (std::int64_t p)
    {
        const double x = double (p) / factor;
        const auto i = (std::int64_t) std::floor (x);
        const auto f = float (x - double (i));
        return take.original (i) * (1.0f - f) + take.original (i + 1) * f;
    };
}

/** Samples of out (from `from`) in [a, b) that are not exactly the input. */
std::int64_t notInput (const std::vector<float>& out, std::int64_t from, std::int64_t a, std::int64_t b, const std::function<float (std::int64_t)>& input)
{
    std::int64_t n = 0;
    for (auto p = a; p < b; ++p) n += out[std::size_t (p - from)] != input (p) ? 1 : 0;
    return n;
}
} // namespace

VM_TEST ("region sync: audio the host stretches throughout passes through once found, without switching back and forth (R3-06)")
{
    const auto path = vocalPath();
    std::shared_ptr<AudioData> audio = breathyMelody();
    if (! path.empty())
    {
        juce::String error;
        const auto file = loadAudioFile (juce::File (path), error);
        if (file != nullptr && file->sampleRate == rate)
        {
            audio = std::make_shared<AudioData>();
            audio->sampleRate = rate;
            const auto frames = std::min<std::size_t> (file->numFrames(), (std::size_t) at (20.0));
            audio->channels.assign (1, std::vector<float> (frames, 0.0f));
            for (const auto& ch : file->channels)
                for (std::size_t i = 0; i < frames; ++i) audio->channels[0][i] += ch[i] / float (file->channels.size());
        }
    }
    std::printf ("    %s\n", path.empty() ? "synthetic take (no test vocal)" : "the test vocal");
    Take take (audio);
    CHECK (take.record());
    if (take.id == 0) return;
    const auto input = stretched (take, 1.004);
    const auto end = (std::int64_t) audio->numFrames();
    for (const bool offline : { true, false })
    {
        take.engine.prepare (rate, blockSize); // (forget the verdicts)
        const auto before = take.engine.hostMismatch().serial;
        const auto out = take.host.play (0, end, input, offline);
        const auto reports = take.engine.hostMismatch().serial - before;
        // where it is first found, and how much of the rest is not the host's audio
        std::int64_t found = end; // from here on 0.2 s of the input
        for (std::int64_t p = 0; p + at (0.2) < end && found == end; p += 64)
            if (notInput (out[0], 0, p, p + at (0.2), input) == 0) found = p;
        {
            std::string spans;
            for (std::int64_t a = 0; a < end; a += at (1.0))
                spans += " " + std::to_string (notInput (out[0], 0, a, std::min (end, a + at (1.0)), input) * 1000 / at (1.0));
            std::printf ("    not the input per second (per mille):%s\n", spans.c_str());
        }
        const auto after = found + at (0.05);
        const auto rest = after < end ? notInput (out[0], 0, after, end, input) : 0;
        std::printf ("    %s: found at %.3f s, %u report(s); after it %.3f %% of the samples are not the input\n", offline ? "offline" : "realtime",
                     double (found) / rate, unsigned (reports), after < end ? 100.0 * double (rest) / double (end - after) : 0.0);
        CHECK (found < at (2.0));
        CHECK (rest <= at (0.01)); // (no stretch plays the edits again)
        CHECK (reports >= 1 && reports <= 2);
    }
    // the next playback passes it through from its start
    const auto again = take.host.play (at (1.0), at (3.0), input, true);
    CHECK (notInput (again[0], at (1.0), at (1.0), at (3.0), input) == 0);
    // not stretched any more: the edits come back
    const auto back = take.host.play (0, at (3.0), take.shifted (0.0), true);
    const auto edited = take.rendered (at (1.0), at (3.0));
    CHECK (worstOver (back[0], 0, at (1.0), at (3.0), [&] (std::int64_t p) { return edited[std::size_t (p - at (1.0))]; }) < 1.0e-6);
}

VM_TEST ("region sync: clear sound in the host where the transfer recorded only room tone is other audio (R3-06)")
{
    Take take (breathyMelody()); // room tone at -66 dBFS between the tones
    CHECK (take.record());
    if (take.id == 0) return;
    // the host plays a loud burst over the first gap (0.34-0.42 s) and the take otherwise
    const auto burst = [&] (std::int64_t p)
    {
        if (p >= at (0.35) && p < at (0.41)) return 0.3f * float (std::sin (0.04 * double (p)));
        return take.original (p);
    };
    const auto before = take.engine.hostMismatch().serial;
    const auto out = take.host.play (0, at (1.5), burst, true);
    CHECK (take.engine.hostMismatch().serial > before);
    std::printf ("    burst: %lld of its samples after the first 45 ms are not the input\n",
                 (long long) notInput (out[0], 0, at (0.395), at (0.41), burst));
    CHECK (notInput (out[0], 0, at (0.395), at (0.41), burst) == 0);
}

VM_TEST ("region sync: several places found between two polls are all counted, the earliest is named (R3-06)")
{
    Take take;
    CHECK (take.record());
    if (take.id == 0) return;
    // two separate playbacks, each over a moved place, with no poll in between
    const auto away = take.shifted (2.0);
    take.host.play (at (1.1), at (1.5), away);
    take.host.play (0, at (0.4), away);
    const auto pending = take.engine.pendingHostMismatchPlace();
    CHECK (pending.has_value());
    if (! pending.has_value()) return;
    std::printf ("    %d places, first at %.3f s, latest at %.3f s\n", pending->places, pending->firstAtSeconds, pending->atSeconds);
    CHECK (pending->places == 2);
    CHECK (pending->firstAtSeconds < 0.1);
    CHECK (pending->atSeconds < 0.1); // the latest found
    take.engine.acknowledgeHostMismatch();
    CHECK (! take.engine.pendingHostMismatchPlace().has_value());
}
