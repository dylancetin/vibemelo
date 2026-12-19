// Rendered audio depends on the document only (R2-05, R2-06): the cache of an engine that was edited step by step
// is bit-identical to the cache of a fresh engine that loaded the saved state, and an offline bounce that starts
// while the cache is still being rebuilt after an edit plays no stale audio.
#include "Core/Edit/Macros.h"
#include "Core/Edit/NoteOps.h"
#include "EngineTestKit.h"
#include "Engine/AudioFileIO.h"
#include <atomic>

using namespace vm;
using namespace vmtest;

namespace
{
constexpr double rate = 44100.0;

/** Legato singing: phrases of notes that glide into each other without a break (the analysis cuts them into notes
    that join on the timeline and in the source, which the renderer resynthesises as one), with vibrato, some
    breath noise and short pauses between the phrases. */
std::shared_ptr<AudioData> legatoVoice (double seconds)
{
    auto a = std::make_shared<AudioData>();
    a->sampleRate = rate;
    const auto frames = (std::size_t) std::llround (seconds * rate);
    std::vector<float> mono (frames, 0.0f);
    const double twoPi = 6.283185307179586, phrase = 2.6, pause = 0.35, step = 0.43;
    const int melody[] = { 57, 59, 60, 62, 60, 64, 62, 59, 57, 55, 57, 60 };
    double phase = 0.0;
    std::uint32_t noise = 12345;
    for (std::size_t i = 0; i < frames; ++i)
    {
        const double t = double (i) / rate;
        const int p = int (t / (phrase + pause));
        const double local = t - double (p) * (phrase + pause);
        if (local >= phrase) continue;
        const int k = int (local / step);
        const double inStep = local - double (k) * step;
        const auto noteAt = [&] (int j) { return double (melody[(p * 5 + j) % 12]); };
        double midi = noteAt (k);
        if (inStep < 0.04 && k > 0) midi = noteAt (k - 1) + (midi - noteAt (k - 1)) * inStep / 0.04; // glide
        midi += 0.3 * std::sin (twoPi * 5.5 * t) * std::min (1.0, inStep / 0.15);                      // vibrato
        phase += twoPi * 440.0 * std::pow (2.0, (midi - 69.0) / 12.0) / rate;
        const double env = std::min ({ 1.0, local / 0.03, (phrase - local) / 0.05 });
        double v = 0.0;
        for (int h = 1; h <= 10; ++h) v += std::sin (phase * h) / double (h) * (h == 3 || h == 4 ? 1.6 : 1.0);
        noise = noise * 1664525u + 1013904223u;
        v += 0.02 * (double (noise >> 8) / double (1u << 24) - 0.5);
        mono[i] = float (0.2 * env * v);
    }
    a->channels.push_back (std::move (mono));
    return a;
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

/** The first `seconds` of the test vocal, mono (null if there is none). */
std::shared_ptr<AudioData> realVocal (double seconds)
{
    const auto path = vocalPath();
    if (path.empty()) return nullptr;
    juce::String error;
    const auto file = loadAudioFile (juce::File (path), error);
    if (file == nullptr || file->channels.empty()) return nullptr;
    auto audio = std::make_shared<AudioData>();
    audio->sampleRate = file->sampleRate;
    const auto frames = std::min<std::size_t> (file->numFrames(), (std::size_t) std::llround (seconds * file->sampleRate));
    audio->channels.assign (1, std::vector<float> (frames, 0.0f));
    for (const auto& ch : file->channels)
        for (std::size_t i = 0; i < frames; ++i) audio->channels[0][i] += ch[i] / float (file->channels.size());
    return audio;
}

/** Notes that join the next note without a break on the timeline and in the source (inside a run). */
std::vector<NoteId> joinedNotes (const Track& t)
{
    std::vector<NoteId> out;
    for (std::size_t i = 0; i + 1 < t.notes.size(); ++i)
    {
        const auto& a = t.notes[i];
        const auto& b = t.notes[i + 1];
        if (std::abs (b.start - a.end) < 1.0e-9 && std::abs (b.srcStart - a.srcEnd) < 1.0e-9) out.push_back (a.id);
    }
    return out;
}

/** The whole rendered track from the cache (a second past its end). */
std::vector<std::vector<float>> cached (const Engine& e, TrackId id)
{
    const auto* t = e.document().findTrack (id);
    std::vector<std::vector<float>> out;
    if (t == nullptr) return out;
    e.readRenderedAudio (id, 0, int (std::ceil ((t->endTime() + 1.0) * e.sampleRate())), out);
    return out;
}

/** Where two renders differ: the first and last differing sample, the largest difference. */
struct Diff
{
    std::int64_t first = -1, last = -1;
    double worst = 0.0;
};
Diff compare (const std::vector<std::vector<float>>& a, const std::vector<std::vector<float>>& b)
{
    Diff d;
    if (a.size() != b.size()) { d.first = 0; d.worst = 1.0e9; return d; }
    for (std::size_t c = 0; c < a.size(); ++c)
    {
        if (a[c].size() != b[c].size()) { d.first = 0; d.worst = 1.0e9; return d; }
        for (std::size_t i = 0; i < a[c].size(); ++i)
            if (a[c][i] != b[c][i]) // bit-identical, not "close"
            {
                if (d.first < 0 || std::int64_t (i) < d.first) d.first = std::int64_t (i);
                d.last = std::max (d.last, std::int64_t (i));
                d.worst = std::max (d.worst, double (std::abs (a[c][i] - b[c][i])));
            }
    }
    return d;
}
bool identical (const Diff& d, const char* what)
{
    if (d.first < 0) std::printf ("    %s: bit-identical\n", what);
    else std::printf ("    %s: differ %.3f - %.3f s, max %.4f\n", what, double (d.first) / rate, double (d.last) / rate, d.worst);
    return d.first < 0;
}

/** The R2-06 session: Correct Pitch (centre 100 %, drift 49 %) on all notes, then three hand pitch drags on notes
    inside runs, each rendered before the next (as a user works). Returns the edited track's id (0 on failure). */
TrackId editLikeTheUser (Engine& e, std::shared_ptr<AudioData> audio, bool settleBetween)
{
    const auto id = e.addTrack (std::move (audio), "vocal");
    if (! settle (e)) return 0;
    const auto* t = e.document().findTrack (id);
    if (t == nullptr || t->notes.size() < 6) return 0;
    e.session().perform ("Correct Pitch", [&] (Document& d)
    {
        auto& track = *d.findTrack (id);
        edit::NoteIds all;
        for (const auto& n : track.notes) all.push_back (n.id);
        edit::CorrectPitchOptions o;
        o.centerPercent = 100.0f;
        o.driftPercent = 49.0f;
        edit::correctPitch (d, track, all, o);
        return RenderRanges();
    });
    if (settleBetween && ! settle (e)) return 0;
    const auto joined = joinedNotes (*e.document().findTrack (id));
    std::printf ("    %d notes, %d of them join the next one\n", int (e.document().findTrack (id)->notes.size()), int (joined.size()));
    if (joined.size() < 3) return 0;
    const double shifts[] = { -1.0, 1.0, 1.0 };
    for (int k = 0; k < 3; ++k)
    {
        const auto note = joined[joined.size() * std::size_t (k + 1) / 4];
        // a drag: several small steps in one gesture, as the mouse moves
        e.session().beginGesture ("Move Pitch");
        for (int s = 1; s <= 4; ++s)
            e.session().updateGesture ([&] (Document& d)
            {
                auto& track = *d.findTrack (id);
                edit::movePitch (d, track, { note }, shifts[k] / 4.0);
                return RenderRanges();
            });
        e.session().endGesture();
        if (settleBetween && ! settle (e)) return 0;
    }
    return settle (e) ? id : 0;
}

/** Saves e's state and loads it into a fresh engine (a project reopened); returns the loaded engine settled. */
std::unique_ptr<Engine> reopened (Engine& e, int renderThreads = 0)
{
    juce::MemoryBlock blob;
    e.saveState (blob);
    auto o = manualOptions();
    o.renderThreads = renderThreads;
    auto fresh = std::make_unique<Engine> (o);
    if (fresh->loadState (blob.getData(), blob.getSize()).failed() || ! settle (*fresh)) return nullptr;
    return fresh;
}

void checkReopenedRendersTheSame (std::shared_ptr<AudioData> audio)
{
    Engine edited (manualOptions());
    const auto id = editLikeTheUser (edited, audio, true);
    CHECK (id != 0);
    if (id == 0) return;
    const auto before = cached (edited, id);
    CHECK (energy (before.front()) > 0.0);

    // the project reopened: the same document, rendered from scratch
    const auto fresh = reopened (edited);
    CHECK (fresh != nullptr);
    if (fresh == nullptr) return;
    CHECK (sameDocuments (edited.document(), fresh->document()));
    CHECK (identical (compare (before, cached (*fresh, id)), "edited step by step vs reopened"));

    // ... with another number of render threads (another order of rendering): the same again
    const auto single = reopened (edited, 1);
    CHECK (single != nullptr);
    if (single != nullptr) CHECK (identical (compare (before, cached (*single, id)), "reopened, one render thread"));

    // and what the cache holds is what the renderer gives for the document in one piece
    const auto* t = fresh->document().findTrack (id);
    const auto length = std::int64_t (before.front().size());
    CHECK (identical (compare (before, renderDirect (*t, rate, 0, int (length))), "cache vs one-piece render"));

    // edited without waiting for the render between the steps: the same audio once it has caught up
    Engine hurried (manualOptions());
    const auto id2 = editLikeTheUser (hurried, audio, false);
    CHECK (id2 != 0);
    if (id2 != 0) CHECK (identical (compare (before, cached (hurried, id2)), "edited without waiting for renders"));
}
} // namespace

VM_TEST ("render: an edited project renders bit-identical after a reopen, legato voice (R2-06)")
{
    checkReopenedRendersTheSame (legatoVoice (12.0));
}

VM_TEST ("render: an edited project renders bit-identical after a reopen, real vocal (R2-06, needs the test vocal)")
{
    const auto audio = realVocal (30.0);
    if (audio == nullptr || audio->sampleRate != rate)
    {
        std::printf ("    skipped: no test vocal at %.0f Hz\n", rate);
        return;
    }
    checkReopenedRendersTheSame (audio);
}

VM_TEST ("render: after every kind of edit, undo and redo the cache is the document rendered in one piece (R2-06)")
{
    Engine e (manualOptions());
    const auto id = e.addTrack (legatoVoice (9.0), "vocal");
    CHECK (settle (e));
    // processed notes that join are synthesised as one chain: every edit below lands inside a chain
    CHECK (e.session().perform ("Correct Pitch", [&] (Document& d)
    {
        auto& track = *d.findTrack (id);
        edit::NoteIds all;
        for (const auto& n : track.notes) all.push_back (n.id);
        edit::CorrectPitchOptions o;
        o.centerPercent = 100.0f;
        o.driftPercent = 49.0f;
        edit::correctPitch (d, track, all, o);
        return RenderRanges();
    }));
    const auto ids = [&] { return joinedNotes (*e.document().findTrack (id)); };
    CHECK (ids().size() >= 12);
    if (ids().size() < 12) return;

    // what the renderer gives for the track as it is now, in one piece
    const auto direct = [&]
    {
        const auto& t = *e.document().findTrack (id);
        const auto source = prepareSource (t.audio, t.pitch);
        RenderRequest r;
        r.source = source.get();
        r.notes = &t.notes;
        r.removedSource = &t.removedSource;
        r.trackOffset = t.offset;
        r.endTime = t.endTime() + 1.0;
        r.sampleRate = rate;
        std::vector<std::vector<float>> out;
        renderTrack (r, out);
        return out;
    };
    const auto check = [&] (const char* what)
    {
        CHECK (settle (e));
        const auto want = direct();
        std::vector<std::vector<float>> got;
        e.readRenderedAudio (id, 0, int (want.front().size()), got);
        CHECK (identical (compare (want, got), what));
    };
    const auto edit = [&] (const char* name, const std::function<void (Document&, Track&, const std::vector<NoteId>&)>& fn)
    {
        const auto joined = ids();
        CHECK (e.session().perform (name, [&] (Document& d) { fn (d, *d.findTrack (id), joined); return RenderRanges(); }));
        check (name);
    };

    // each in the middle of a run, so that the rest of the run must follow
    edit ("pitch", [] (Document& d, Track& t, const std::vector<NoteId>& j) { edit::movePitch (d, t, { j[2] }, 1.0); });
    edit ("drift", [] (Document&, Track& t, const std::vector<NoteId>& j) { edit::setPitchDrift (t, { j[3] }, 0.3f); });
    edit ("formant", [] (Document&, Track& t, const std::vector<NoteId>& j) { edit::setFormantShift (t, { j[5] }, 2.0f); });
    edit ("move", [] (Document& d, Track& t, const std::vector<NoteId>& j) { edit::moveNotes (d.tempo, t, { j[6] }, 0.12); });
    edit ("stretch", [] (Document&, Track& t, const std::vector<NoteId>& j)
    {
        const auto* n = t.findNote (j[8]);
        edit::moveNoteEdge (t, j[8], edit::NoteEdge::End, n->end + 0.1);
    });
    edit ("split", [] (Document& d, Track& t, const std::vector<NoteId>& j)
    {
        const auto* n = t.findNote (j[1]);
        edit::splitNote (d, t.id, j[1], 0.5 * (n->start + n->end));
    });
    edit ("gain and mute", [] (Document&, Track& t, const std::vector<NoteId>& j)
    {
        edit::setGain (t, { j[4] }, -6.0f);
        edit::setMuted (t, { j[9] }, true);
    });
    edit ("delete", [] (Document&, Track& t, const std::vector<NoteId>& j) { edit::deleteNotes (t, { j[10] }); });
    edit ("merge", [] (Document&, Track& t, const std::vector<NoteId>& j)
    {
        for (std::size_t i = 0; i + 1 < t.notes.size(); ++i)
            if (t.notes[i].id == j[0]) { edit::mergeNotes (t, { j[0], t.notes[i + 1].id }); return; }
    });
    // across runs: the last note of a run stretched to the start of the next one (joins the two runs), then the
    // last note of a run moved into the middle of the next one
    const auto lastOfRun = [] (const Track& t, const SourceRange& run) -> const Note*
    {
        for (const auto& n : t.notes)
            if (std::abs (n.end - run.end) < 1.0e-9) return &n;
        return nullptr;
    };
    edit ("stretch into the next run", [&] (Document&, Track& t, const std::vector<NoteId>&)
    {
        const auto runs = noteRuns (t.notes);
        CHECK (runs.size() >= 3);
        if (runs.size() < 3) return;
        const auto* n = lastOfRun (t, runs[0]);
        CHECK (n != nullptr);
        if (n != nullptr) edit::moveNoteEdge (t, n->id, edit::NoteEdge::End, runs[1].start);
    });
    CHECK (noteRuns (e.document().findTrack (id)->notes).size() >= 2);
    edit ("move into the next run", [&] (Document& d, Track& t, const std::vector<NoteId>&)
    {
        const auto runs = noteRuns (t.notes);
        CHECK (runs.size() >= 2);
        if (runs.size() < 2) return;
        const auto* n = lastOfRun (t, runs[runs.size() - 2]);
        CHECK (n != nullptr);
        if (n != nullptr)
        {
            const auto& next = runs.back();
            const double target = 0.5 * (next.start + next.end);
            edit::moveNotes (d.tempo, t, { n->id }, target - n->start);
        }
    });

    // undo everything, Correct Pitch too, and redo it
    for (int k = 0; k < 12; ++k)
    {
        CHECK (e.session().undo());
        check ("undo");
    }
    for (int k = 0; k < 12; ++k)
    {
        CHECK (e.session().redo());
        check ("redo");
    }
}

// ---- R2-05: the first offline bounce after a reopen and an edit ------------------------------------------------

namespace
{
constexpr int blockSize = 512;
constexpr double blockMs = 1000.0 * blockSize / rate;
std::atomic<double> fakeNow { 1000.0 };
double fakeClock() { return fakeNow.load(); }

/** A host that plays a region (the audio at `offset`) into the plugin, block by block, on a fake clock. */
struct RegionHost
{
    RegionHost (Engine& e, std::shared_ptr<const AudioData> a, double regionOffset)
        : engine (e), audio (std::move (a)), offset ((std::int64_t) std::llround (regionOffset * rate)), buffer (2, blockSize)
    {
        engine.prepare (rate, blockSize);
        engine.update();
    }
    float input (std::int64_t pos) const
    {
        const auto i = pos - offset;
        return i >= 0 && i < (std::int64_t) audio->numFrames() ? audio->channels[0][std::size_t (i)] : 0.0f;
    }
    std::vector<float> block (bool playing, bool nonRealtime)
    {
        HostTransport h;
        h.playing = playing;
        h.hasTimeSamples = true;
        h.timeSamples = pos;
        h.timeSeconds = double (pos) / rate;
        h.bpm = 120.0;
        for (int i = 0; i < blockSize; ++i)
        {
            buffer.setSample (0, i, input (pos + i));
            buffer.setSample (1, i, input (pos + i));
        }
        engine.process (buffer, &h, nonRealtime);
        std::vector<float> out (buffer.getReadPointer (0), buffer.getReadPointer (0) + blockSize);
        if (playing) pos += blockSize;
        fakeNow.store (fakeNow.load() + (nonRealtime ? 1.0 : blockMs)); // an offline bounce runs faster than realtime
        return out;
    }
    /** An offline bounce of [0, to): the message thread does not run in between (the worst case). */
    std::vector<float> bounce (std::int64_t to)
    {
        pos = 0;
        std::vector<float> out;
        while (pos < to)
        {
            const auto b = block (true, true);
            out.insert (out.end(), b.begin(), b.end());
        }
        block (false, true);
        return out;
    }
    /** The host does not call process() for a while (Logic with the transport stopped); the message thread runs. */
    void idle (double ms)
    {
        for (double t = 0.0; t < ms; t += 20.0)
        {
            fakeNow.store (fakeNow.load() + 20.0);
            engine.update();
        }
    }

    Engine& engine;
    std::shared_ptr<const AudioData> audio;
    std::int64_t offset;
    juce::AudioBuffer<float> buffer;
    std::int64_t pos = 0;
};
} // namespace

VM_TEST ("render: the first offline bounce after a reopen and an edit plays no stale audio (R2-05)")
{
    // the saved project: a phrase whose region starts at 2 s, with a pitch edit
    const double regionStart = 2.0;
    const auto audio = legatoVoice (6.0);
    juce::MemoryBlock saved;
    TrackId id = 0;
    {
        Engine e (manualOptions());
        id = e.addTrack (audio, "vocal", regionStart);
        CHECK (settle (e));
        e.session().perform ("Shift", [&] (Document& d)
        {
            auto& t = *d.findTrack (id);
            edit::movePitch (d, t, { t.notes[t.notes.size() / 2].id }, 2.0);
            return RenderRanges();
        });
        CHECK (settle (e));
        e.saveState (saved);
    }

    auto o = manualOptions();
    o.hosted = true;
    o.clock = &fakeClock;
    Engine engine (o);
    RegionHost host (engine, audio, regionStart);
    // reopened: the host restores the state and calls a few times with its transport stopped, then stops calling
    CHECK (engine.loadState (saved.getData(), saved.getSize()).wasOk());
    CHECK (settle (engine));
    for (int k = 0; k < 4; ++k) host.block (false, false);
    host.idle (1000.0);

    // the user presses a note in the middle (an audition the host does not play: it is not calling) and drags it
    // 1.5 s later, stretching the note before it; then bounces at once, while the cache is still being rebuilt
    const auto& notes = engine.document().findTrack (id)->notes;
    CHECK (notes.size() >= 4);
    if (notes.size() < 4) return;
    const auto moved = notes[notes.size() / 2].id;
    engine.pauseRenderingForTests (true); // the edit's re-render must still be under way when the bounce starts
    engine.auditionNote (id, moved);
    engine.session().beginGesture ("Move Notes");
    for (int s = 1; s <= 6; ++s)
        engine.session().updateGesture ([&] (Document& d)
        {
            auto& t = *d.findTrack (id);
            edit::moveNotes (d.tempo, t, { moved }, 0.25);
            return RenderRanges();
        });
    engine.session().endGesture();
    host.idle (100.0);
    CHECK (engine.pendingRenderWork() > 0); // the bounce starts while rendering is under way
    const auto end = (std::int64_t) std::ceil ((engine.document().endTime() + 0.5) * rate);
    engine.pauseRenderingForTests (false);
    const auto first = host.bounce (end);

    // before the region the project is silent
    const auto regionSample = (std::int64_t) std::llround (regionStart * rate);
    double before = 0.0;
    for (std::int64_t i = 0; i < regionSample; ++i) before = std::max (before, double (std::abs (first[std::size_t (i)])));
    std::printf ("    first bounce before the region: peak %.6f\n", before);
    CHECK (before == 0.0);

    // the first bounce is the second one, and the bounce of the reopened project
    CHECK (settle (engine));
    host.idle (1000.0);
    const auto second = host.bounce (end);
    CHECK (identical (compare ({ first }, { second }), "first vs second bounce"));

    juce::MemoryBlock state;
    engine.saveState (state);
    Engine again (o);
    RegionHost host2 (again, audio, regionStart);
    CHECK (again.loadState (state.getData(), state.getSize()).wasOk());
    CHECK (settle (again));
    host2.idle (1000.0);
    CHECK (identical (compare ({ first }, { host2.bounce (end) }), "first bounce vs bounce after a reopen"));
}
