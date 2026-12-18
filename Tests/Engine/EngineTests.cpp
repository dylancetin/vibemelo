// Engine tests that need no processor: import, session editing and undo, render cache, project files, export.
#include "EngineTestKit.h"

using namespace vm;
using namespace vmtest;

namespace
{
struct CountingListener : SessionListener
{
    void documentChanged (const DocumentChange& c) override
    {
        ++documents;
        lastKind = c.kind;
    }
    void selectionChanged() override { ++selections; }
    void undoStateChanged() override { ++undos; }
    void analysisProgressChanged() override { ++analysis; }
    void renderProgressChanged() override { ++renders; }
    void transportChanged() override { ++transports; }
    void exportProgressChanged() override { ++exports; }
    int documents = 0, selections = 0, undos = 0, analysis = 0, renders = 0, transports = 0, exports = 0;
    DocumentChange::Kind lastKind = DocumentChange::Kind::Edit;
};

/** An engine with one analysed, rendered track. */
struct OneTrack
{
    explicit OneTrack (double seconds = 3.0, double rate = 44100.0, int channels = 1, int tag = 3) : engine (manualOptions())
    {
        engine.prepare (44100.0, 512);
        track = engine.addTrack (makeAudio (seconds, rate, channels, tag), "take");
        ok = settle (engine);
    }
    const Track& get() const { return *engine.document().findTrack (track); }
    Engine engine;
    TrackId track = 0;
    bool ok = false;
};
} // namespace

VM_TEST ("import of a WAV file gives a track with notes")
{
    const auto file = tempDir().getChildFile ("tone.wav");
    const auto audio = makeAudio (3.0, 44100.0, 2, 5);
    CHECK (writeAudioFile (file, *audio, AudioFileFormat::Wav, 24).wasOk());

    Engine engine (manualOptions());
    CountingListener listener;
    engine.session().addListener (&listener);
    const auto job = engine.importFile (file);
    CHECK (job != 0);
    CHECK (engine.isAnalysing());
    CHECK (engine.jobs().size() == 1);
    CHECK (settle (engine));
    CHECK (engine.jobs().empty());
    CHECK (engine.lastImportError().isEmpty());

    const auto& doc = engine.document();
    CHECK (doc.tracks.size() == 1);
    if (doc.tracks.size() != 1) return;
    const auto& t = doc.tracks.front();
    CHECK (t.name == "tone");
    CHECK (t.audio != nullptr && t.audio->numChannels() == 2 && t.audio->numFrames() == audio->numFrames());
    CHECK (t.pitch != nullptr);
    CHECK (! t.notes.empty());
    for (std::size_t i = 0; i < t.notes.size(); ++i)
    {
        CHECK (t.notes[i].id != 0);
        CHECK (t.notes[i].end > t.notes[i].start);
        if (i > 0) CHECK (t.notes[i].start >= t.notes[i - 1].end && t.notes[i].id != t.notes[i - 1].id);
    }
    CHECK (engine.session().activeTrackId() == t.id);
    CHECK (engine.session().undoName() == "Import tone");
    CHECK (engine.session().trackExtra (t.id) != nullptr && engine.session().trackExtra (t.id)->sourceFile == file.getFullPathName());
    CHECK (listener.documents >= 2); // track added, notes arrived
    CHECK (listener.lastKind == DocumentChange::Kind::Amend);
    CHECK (listener.analysis > 0);
    // the 24 bit file comes back as written (within 24 bit rounding)
    CHECK (maxDifference (t.audio->channels[0], audio->channels[0]) < 1.0e-6);
    // the imported file is known as source audio (the export refuses to write over it)
    CHECK (engine.isProjectSourceFile (file));
    CHECK (engine.isProjectSourceFile (juce::File (file.getParentDirectory().getFullPathName() + "/./tone.wav")));
    CHECK (! engine.isProjectSourceFile (file.getSiblingFile ("tone-vibemelo.wav")));
    CHECK (! engine.isProjectSourceFile (juce::File()));
    CHECK (! engine.isProjectSourceFile (file.getSiblingFile ("missing.wav")));

    // undo removes the track, redo brings it back analysed (no second analysis)
    CHECK (engine.session().undo());
    CHECK (engine.document().tracks.empty());
    CHECK (engine.session().redo());
    CHECK (engine.document().tracks.size() == 1 && ! engine.document().tracks.front().notes.empty());
    CHECK (! engine.isAnalysing());
    engine.session().removeListener (&listener);
}

VM_TEST ("several imports are queued and a bad file reports an error")
{
    Engine engine (manualOptions());
    const auto a = tempDir().getChildFile ("a.flac"), b = tempDir().getChildFile ("b.aiff"), bad = tempDir().getChildFile ("bad.wav");
    CHECK (writeAudioFile (a, *makeAudio (1.5, 48000.0, 1, 2), AudioFileFormat::Flac, 16).wasOk());
    CHECK (writeAudioFile (b, *makeAudio (2.5, 44100.0, 2, 4), AudioFileFormat::Aiff, 24).wasOk());
    bad.replaceWithText ("this is not audio");
    engine.importFile (a);
    engine.importFile (bad);
    engine.importFile (b);
    CHECK (engine.jobs().size() == 3);
    CHECK (settle (engine));
    CHECK (engine.document().tracks.size() == 2);
    if (engine.document().tracks.size() != 2) return;
    CHECK (engine.document().tracks[0].name == "a" && engine.document().tracks[1].name == "b");
    CHECK (engine.document().tracks[0].audio->sampleRate == 48000.0);
    CHECK (! engine.document().tracks[0].notes.empty() && ! engine.document().tracks[1].notes.empty());
    CHECK (engine.document().tracks[0].colour != engine.document().tracks[1].colour);
}

VM_TEST ("edit, undo and redo restore the exact state")
{
    OneTrack f;
    CHECK (f.ok);
    auto& session = f.engine.session();
    const auto original = f.get().notes;
    CHECK (original.size() >= 2);
    const auto id = original[1].id;
    session.setSelection ({ id });

    CHECK (session.perform ("Transpose", [&] (Document& d)
    {
        auto* n = d.findTrack (f.track)->findNote (id);
        n->pitchShift = 2.5f;
        n->start += 0.125;
        n->timeHandles.push_back ({ n->srcStart + 0.3, n->start + 0.4 });
        return RenderRanges();
    }));
    const auto edited = f.get().notes;
    CHECK (! notesEqual (original, edited));
    CHECK (session.canUndo() && ! session.canRedo());
    CHECK (session.undoName() == "Transpose");
    session.clearSelection();

    CHECK (session.undo());
    CHECK (notesEqual (f.get().notes, original));
    CHECK (session.redoName() == "Transpose");
    CHECK (session.isSelected (id)); // the selection of that moment comes back too
    CHECK (session.redo());
    CHECK (notesEqual (f.get().notes, edited));
    CHECK (! session.canRedo());

    // an edit that changes nothing is not an undo step
    const auto name = session.undoName();
    CHECK (! session.perform ("Nothing", [] (Document&) { return RenderRanges(); }));
    CHECK (session.undoName() == name);

    // a new edit after undo drops the redo history; deleting a selected note prunes the selection
    CHECK (session.undo());
    session.setSelection ({ id });
    CHECK (session.perform ("Delete", [&] (Document& d)
    {
        auto& notes = d.findTrack (f.track)->notes;
        notes.erase (notes.begin() + 1);
        return RenderRanges();
    }));
    CHECK (! session.canRedo());
    CHECK (session.selection().empty());
    CHECK (session.undo());
    CHECK (notesEqual (f.get().notes, original));
}

VM_TEST ("a gesture collapses into one undo step")
{
    OneTrack f;
    auto& session = f.engine.session();
    CountingListener listener;
    session.addListener (&listener);
    const auto original = f.get().notes;
    const auto id = original[0].id;
    const auto undoBefore = session.undoName();

    session.beginGesture ("Drag Pitch");
    CHECK (session.isGestureActive());
    for (int step = 1; step <= 6; ++step)
        session.updateGesture ([&] (Document& d)
        {
            d.findTrack (f.track)->findNote (id)->pitchShift += float (step) * 0.5f; // relative to the state at gesture start
            return RenderRanges();
        });
    CHECK (listener.documents == 6);
    CHECK (listener.lastKind == DocumentChange::Kind::Gesture);
    CHECK_NEAR (f.get().findNote (id)->pitchShift, 3.0, 1e-6); // the last update only, not the sum
    session.endGesture();
    CHECK (! session.isGestureActive());
    CHECK (session.undoName() == "Drag Pitch");

    CHECK (session.undo());
    CHECK (notesEqual (f.get().notes, original));
    CHECK (session.undoName() == undoBefore); // exactly one step was added
    CHECK (session.redo());
    CHECK_NEAR (f.get().findNote (id)->pitchShift, 3.0, 1e-6);
    CHECK (session.undo());

    // a cancelled gesture and a gesture that ends where it began leave no step
    session.beginGesture ("Drag");
    session.updateGesture ([&] (Document& d) { d.findTrack (f.track)->findNote (id)->gainDb = -6.0f; return RenderRanges(); });
    session.cancelGesture();
    CHECK (notesEqual (f.get().notes, original));
    session.beginGesture ("Drag");
    session.updateGesture ([&] (Document& d) { d.findTrack (f.track)->findNote (id)->gainDb = -6.0f; return RenderRanges(); });
    session.updateGesture ([] (Document&) { return RenderRanges(); });
    session.endGesture();
    CHECK (session.undoName() == undoBefore);
    CHECK (settle (f.engine));
    session.removeListener (&listener);
}

VM_TEST ("the render cache converges after edits and matches renderTrack")
{
    OneTrack f (3.0, 48000.0, 2, 9); // source at 48 kHz, playback at 44.1 kHz
    CHECK (f.ok);
    auto& engine = f.engine;
    const double sr = engine.sampleRate();
    CHECK (sr == 44100.0);

    const auto compare = [&] (std::int64_t start, int num)
    {
        std::vector<std::vector<float>> cached;
        CHECK (engine.readRenderedAudio (f.track, start, num, cached));
        const auto direct = renderDirect (f.get(), sr, start, num);
        CHECK (cached.size() == 2 && direct.size() == 2);
        if (cached.size() != 2 || direct.size() != 2) return;
        CHECK (maxDifference (cached[0], direct[0]) < 1.0e-5);
        CHECK (maxDifference (cached[1], direct[1]) < 1.0e-5);
        CHECK (energy (direct[0]) > 0.0);
    };
    compare (0, 30000);
    compare (12345, 54321); // not aligned to cache blocks

    // a note edit schedules exactly the blocks around the note and the cache converges again
    const auto id = f.get().notes[1].id;
    const auto before = engine.pendingRenderWork();
    CHECK (before == 0);
    engine.session().perform ("Edit", [&] (Document& d)
    {
        auto* n = d.findTrack (f.track)->findNote (id);
        n->pitchShift = 3.0f;
        n->start += 0.2;
        n->end += 0.2;
        return RenderRanges();
    });
    CHECK (engine.pendingRenderWork() > 0);
    CHECK (engine.pendingRenderWork() < int (3.0 * sr / TrackCache::blockSize) + 2); // not the whole track
    CHECK (settle (engine));
    compare (0, int (3.3 * sr));

    // moving the whole track re-renders it; what it left behind becomes silence
    engine.session().perform ("Move Track", [&] (Document& d)
    {
        auto* t = d.findTrack (f.track);
        t->offset += 1.0;
        for (auto& n : t->notes) { n.start += 1.0; n.end += 1.0; }
        return RenderRanges();
    });
    CHECK (settle (engine));
    compare (0, int (4.5 * sr));
    std::vector<std::vector<float>> head;
    engine.readRenderedAudio (f.track, 0, int (0.9 * sr), head);
    CHECK (energy (head[0]) == 0.0);

    // undo goes back to the earlier audio
    engine.session().undo();
    CHECK (settle (engine));
    compare (0, int (4.5 * sr));

    // a sample rate change renders everything again at the new rate
    engine.prepare (48000.0, 256);
    CHECK (settle (engine));
    CHECK (engine.sampleRate() == 48000.0);
    std::vector<std::vector<float>> cached;
    engine.readRenderedAudio (f.track, 1000, 100000, cached);
    const auto direct = renderDirect (f.get(), 48000.0, 1000, 100000);
    CHECK (maxDifference (cached[0], direct[0]) < 1.0e-5);
}

VM_TEST ("re-analysis with another algorithm is one undo step")
{
    OneTrack f;
    const auto original = f.get().notes;
    CHECK (f.engine.reanalyse (f.track, Algorithm::Percussive) != 0);
    CHECK (f.engine.isTrackBusy (f.track));
    CHECK (settle (f.engine));
    CHECK (f.get().algorithm == Algorithm::Percussive);
    CHECK (f.engine.session().undoName() == "Change Algorithm");
    CHECK (! f.get().notes.empty() && f.get().notes.front().id != original.front().id);
    f.engine.session().undo();
    CHECK (f.get().algorithm == Algorithm::Melodic);
    CHECK (notesEqual (f.get().notes, original));
    CHECK (settle (f.engine));
}

VM_TEST ("project file round trip and dirty tracking")
{
    const auto file = tempDir().getChildFile ("song.vibemelo");
    Document saved;
    {
        Engine engine (manualOptions());
        CHECK (! engine.isDirty());
        // one track with 24 bit style audio (FLAC path), one with arbitrary floats (packed float path)
        auto integers = std::make_shared<AudioData>();
        integers->sampleRate = 44100.0;
        integers->channels.assign (2, std::vector<float> (60000));
        juce::Random random (42);
        for (auto& c : integers->channels)
            for (auto& v : c) v = float (random.nextInt (juce::Range<int> (-8000000, 8000000)) * 256) * (1.0f / float (0x7fffffff));
        auto floats = makeAudio (2.0, 37123.0, 1, 11); // odd sample rate, values FLAC cannot hold exactly
        floats->channels[0][10] = 1.7f;
        floats->channels[0][11] = -3.0e-12f;
        const auto first = engine.addTrack (integers, "ints");
        const auto second = engine.addTrack (floats, "floats", 1.5);
        CHECK (settle (engine));
        CHECK (engine.isDirty());

        engine.session().perform ("Edit", [&] (Document& d)
        {
            auto* t = d.findTrack (first);
            t->gainDb = -4.5f;
            t->pan = 0.25f;
            t->solo = true;
            t->notes[0].pitchShift = -1.25f;
            t->notes[0].formantShift = 0.5f;
            t->notes[0].timeHandles.push_back ({ 0.25, 0.3 });
            t->notes[0].muted = true;
            d.findTrack (second)->notes[0].kind = NoteKind::Sibilant;
            d.tempo.tempos = { { 0.0, 93.5 }, { 16.0, 120.0 } };
            d.tempo.signatures = { { 0, 6, 8 } };
            d.scale.tonic = 9;
            d.scale.name = "Minor";
            d.scale.degreeCents = { 0, 200, 300, 500, 700, 800, 1000 };
            d.tuning.referenceHz = 442.0;
            d.tuning.centsOffset[4] = -13.7f;
            d.chords.push_back ({ 0.0, 4.0, 9, "m7", 4 });
            return RenderRanges();
        });
        engine.session().setSelection ({ engine.document().findTrack (first)->notes[0].id });
        engine.session().setActiveTrack (second);
        auto snap = engine.session().snap();
        snap.pitchSnap = PitchSnap::Scale;
        snap.gridBeats = 0.5;
        snap.gridTriplets = true;
        engine.session().setSnap (snap);
        engine.session().uiState().setProperty ("zoom", 2.5, nullptr);
        engine.setMasterGainDb (-3.0f);
        engine.setCycleRange (0.5, 1.5);
        engine.setCycleEnabled (true);
        engine.locate (0.75);

        CHECK (engine.saveProject (file).wasOk());
        CHECK (! engine.isDirty());
        CHECK (engine.projectFile() == file);
        saved = engine.document();

        // dirty follows the undo position
        engine.session().perform ("More", [&] (Document& d) { d.findTrack (first)->mute = true; return RenderRanges(); });
        CHECK (engine.isDirty());
        engine.session().undo();
        CHECK (! engine.isDirty());
        engine.session().undo();
        CHECK (engine.isDirty());
    }
    {
        Engine engine (manualOptions());
        CHECK (engine.loadProject (file).wasOk());
        CHECK (! engine.isAnalysing()); // analysis and notes were saved: nothing to analyse again
        CHECK (! engine.isDirty());
        CHECK (! engine.session().canUndo());
        CHECK (engine.projectFile() == file);
        CHECK (sameDocuments (engine.document(), saved));
        CHECK (engine.document().tracks.size() == 2);
        if (engine.document().tracks.size() != 2) return;
        const auto& t = engine.document().tracks[0];
        CHECK (t.notes[0].timeHandles.size() == 1 && t.notes[0].muted);
        CHECK (engine.document().chords.size() == 1 && engine.document().chords[0].quality == "m7");
        CHECK (engine.document().tempo.tempos.size() == 2);
        CHECK (engine.session().activeTrackId() == engine.document().tracks[1].id);
        CHECK (engine.session().selection().size() == 1 && engine.session().isSelected (t.notes[0].id));
        CHECK (engine.session().snap().pitchSnap == PitchSnap::Scale && engine.session().snap().gridTriplets);
        CHECK_NEAR (double (engine.session().uiState().getProperty ("zoom")), 2.5, 1e-12);
        CHECK_NEAR (engine.masterGainDb(), -3.0, 1e-6);
        CHECK (engine.isCycleEnabled());
        CHECK_NEAR (engine.cycleRange().end, 1.5, 1e-12);
        CHECK_NEAR (engine.position(), 0.75, 1e-12);
        CHECK (settle (engine));

        // a broken file is refused and leaves the project alone
        const auto broken = tempDir().getChildFile ("broken.vibemelo");
        broken.replaceWithText ("VIBEMELO but not really");
        CHECK (engine.loadProject (broken).failed());
        juce::MemoryBlock bytes;
        file.loadFileAsData (bytes);
        ProjectData data;
        CHECK (readProject (bytes.getData(), bytes.getSize() / 2, data).failed()); // truncated
        CHECK (readProject (bytes.getData(), 20, data).failed());
        CHECK (engine.document().tracks.size() == 2);

        engine.newProject();
        CHECK (engine.document().tracks.empty() && engine.projectFile() == juce::File() && ! engine.isDirty());
    }
}

VM_TEST ("a project saved during analysis is analysed after loading")
{
    ProjectData data;
    Track t;
    t.id = data.state.doc.newId();
    t.name = "raw";
    t.audio = makeAudio (2.0, 44100.0, 1, 6);
    data.state.doc.tracks.push_back (t);
    juce::MemoryBlock bytes;
    writeProject (data, bytes);

    Engine engine (manualOptions());
    CHECK (engine.loadState (bytes.getData(), bytes.getSize()).wasOk());
    CHECK (engine.isAnalysing());
    CHECK (settle (engine));
    CHECK (engine.document().tracks.size() == 1 && ! engine.document().tracks[0].notes.empty());
    CHECK (! engine.session().canUndo());
}

VM_TEST ("export writes readable files of the right length")
{
    OneTrack f (2.5, 44100.0, 1, 4);
    auto& engine = f.engine;
    const auto second = engine.addTrack (makeAudio (4.0, 48000.0, 2, 8), "long", 0.5);
    CHECK (settle (engine));
    const auto& doc = engine.document();
    CHECK_NEAR (doc.endTime(), 4.5, 1e-9);

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const auto check = [&] (const juce::File& file, double rate, int channels, int bits, double seconds)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        CHECK (reader != nullptr);
        if (reader == nullptr) return;
        CHECK (reader->sampleRate == rate);
        CHECK (int (reader->numChannels) == channels);
        CHECK (int (reader->bitsPerSample) == bits);
        CHECK (reader->lengthInSamples == (juce::int64) std::llround (seconds * rate));
    };

    // the mix, blocking, with progress
    ExportOptions mix;
    mix.file = tempDir().getChildFile ("mix.wav");
    mix.sampleRate = 44100.0; // (the stub renderer rounds to the nearest source sample: avoid rates where that ties)
    mix.bitDepth = 16;
    float lastProgress = 0.0f;
    int calls = 0;
    CHECK (exportAudio (doc, mix, [&] (float p) { lastProgress = p; ++calls; return true; }).wasOk());
    CHECK (calls > 2 && lastProgress == 1.0f);
    check (mix.file, 44100.0, 2, 16, 4.5);

    // its content is the sum of the tracks
    {
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (mix.file));
        juce::AudioBuffer<float> read (2, 20000);
        reader->read (&read, 0, 20000, 44100, true, true);
        const auto a = renderDirect (*doc.findTrack (f.track), 44100.0, 44100, 20000);
        const auto b = renderDirect (*doc.findTrack (second), 44100.0, 44100, 20000);
        double worst = 0.0;
        for (int i = 0; i < 20000; ++i)
        {
            worst = std::max (worst, double (std::abs (read.getSample (0, i) - (a[0][std::size_t (i)] + b[0][std::size_t (i)]))));
            worst = std::max (worst, double (std::abs (read.getSample (1, i) - (a[0][std::size_t (i)] + b[1][std::size_t (i)]))));
        }
        CHECK (worst < 2.0 / 32768.0);
    }

    // a single track keeps its channel count and ignores mix settings; float WAV, AIFF and FLAC
    ExportOptions single;
    single.track = f.track;
    single.file = tempDir().getChildFile ("track.wav");
    single.bitDepth = 32;
    CHECK (exportAudio (doc, single).wasOk());
    check (single.file, 44100.0, 1, 32, 2.5);
    single.track = second;
    single.file = tempDir().getChildFile ("track.aiff");
    single.format = AudioFileFormat::Aiff;
    single.bitDepth = 24;
    single.sampleRate = 96000.0;
    CHECK (exportAudio (doc, single).wasOk());
    check (single.file, 96000.0, 2, 24, 4.5);
    single.file = tempDir().getChildFile ("part.flac");
    single.format = AudioFileFormat::Flac;
    single.sampleRate = 44100.0;
    single.startTime = 1.0;
    single.endTime = 2.25;
    CHECK (exportAudio (doc, single).wasOk());
    check (single.file, 44100.0, 2, 24, 1.25);

    // cancelling removes the partial file; an impossible format fails cleanly
    mix.file = tempDir().getChildFile ("cancelled.wav");
    CHECK (exportAudio (doc, mix, [] (float) { return false; }).failed());
    CHECK (! mix.file.existsAsFile());
    single.track = 9999;
    CHECK (exportAudio (doc, single).failed());

    // in the background through the engine
    CountingListener listener;
    engine.session().addListener (&listener);
    ExportOptions background;
    background.file = tempDir().getChildFile ("background.wav");
    CHECK (engine.startExport (background));
    CHECK (! engine.startExport (background)); // one at a time
    CHECK (pumpUntil (engine, [&] { return ! engine.isExporting(); }));
    CHECK (engine.lastExportResult().wasOk());
    CHECK (listener.exports >= 2);
    check (background.file, 44100.0, 2, 24, 4.5);
    engine.session().removeListener (&listener);
}

VM_TEST ("changing the active track drops the other track's notes from the selection")
{
    Engine engine (manualOptions());
    const auto first = engine.addTrack (makeAudio (2.0, 44100.0, 1, 1), "a");
    const auto second = engine.addTrack (makeAudio (2.0, 44100.0, 1, 3), "b");
    CHECK (settle (engine));
    auto& session = engine.session();
    const auto* a = engine.document().findTrack (first);
    const auto* b = engine.document().findTrack (second);
    CHECK (a != nullptr && b != nullptr && ! a->notes.empty() && ! b->notes.empty());
    if (a == nullptr || b == nullptr || a->notes.empty() || b->notes.empty()) return;

    CountingListener counter;
    session.addListener (&counter);
    session.setActiveTrack (first);
    session.setSelection ({ a->notes[0].id });
    const int before = counter.selections;
    session.setActiveTrack (second);
    CHECK (session.selection().empty());       // nothing of the track now being edited was selected
    CHECK (counter.selections == before + 1);  // and listeners were told

    // a selection that already belongs to the new active track is kept
    session.setSelection ({ a->notes[0].id, b->notes[0].id });
    session.setActiveTrack (first);
    CHECK (session.selection() == std::set<NoteId> { a->notes[0].id });
    session.removeListener (&counter);
}

VM_TEST ("an export that is over before the next update is still reported, start and end")
{
    OneTrack f;
    CHECK (f.ok);
    CountingListener counter;
    f.engine.session().addListener (&counter);
    ExportOptions o;
    o.file = tempDir().getChildFile ("short-export.wav");
    CHECK (f.engine.startExport (o));
    CHECK (counter.exports == 1);       // told at once that an export runs
    CHECK (f.engine.isExporting());
    std::this_thread::sleep_for (std::chrono::milliseconds (1500)); // long over; no update() in between
    f.engine.update();
    CHECK (! f.engine.isExporting());
    CHECK (counter.exports >= 2);       // and that it ended
    CHECK (f.engine.lastExportResult().wasOk());
    CHECK (o.file.existsAsFile());
    f.engine.session().removeListener (&counter);
}

VM_TEST ("failed imports are counted, so an old error is not mistaken for a new one")
{
    Engine engine (manualOptions());
    const auto good = tempDir().getChildFile ("count-good.wav"), bad = tempDir().getChildFile ("count-bad.wav");
    CHECK (writeAudioFile (good, *makeAudio (1.5, 44100.0, 1, 2), AudioFileFormat::Wav, 16).wasOk());
    bad.replaceWithText ("this is not audio");
    CHECK (engine.importErrorCount() == 0);
    engine.importFile (bad);
    CHECK (settle (engine));
    CHECK (engine.importErrorCount() == 1 && engine.lastImportError().isNotEmpty());

    // a cancelled import neither clears the old text nor counts as a new failure
    const auto job = engine.importFile (good);
    engine.cancelJob (job);
    CHECK (settle (engine));
    CHECK (engine.importErrorCount() == 1);

    engine.importFile (bad);
    CHECK (settle (engine));
    CHECK (engine.importErrorCount() == 2);
    engine.importFile (good);
    CHECK (settle (engine));
    CHECK (engine.importErrorCount() == 2 && engine.lastImportError().isEmpty());
}

VM_TEST ("a source file is recognised through a symlinked folder, both ways")
{
    const auto real = tempDir().getChildFile ("source-real");
    real.deleteRecursively();
    CHECK (real.createDirectory().wasOk());
    const auto link = tempDir().getChildFile ("source-link");
    link.deleteFile();
    CHECK (real.createSymbolicLink (link, true));
    const auto audio = makeAudio (1.0, 44100.0, 1, 2);
    CHECK (writeAudioFile (real.getChildFile ("take.wav"), *audio, AudioFileFormat::Wav, 24).wasOk());
    CHECK (writeAudioFile (real.getChildFile ("other.wav"), *audio, AudioFileFormat::Wav, 24).wasOk());

    for (const bool viaLink : { true, false })
    {
        Engine engine (manualOptions());
        const auto imported = (viaLink ? link : real).getChildFile ("take.wav");
        const auto alias = (viaLink ? real : link).getChildFile ("take.wav");
        CHECK (alias.getFullPathName() != imported.getFullPathName());
        CHECK (engine.importFile (imported) != 0);
        CHECK (settle (engine));
        CHECK (engine.document().tracks.size() == 1);
        CHECK (engine.isProjectSourceFile (imported));
        CHECK (engine.isProjectSourceFile (alias));
        CHECK (! engine.isProjectSourceFile (alias.getSiblingFile ("other.wav")));
        CHECK (! engine.isProjectSourceFile (imported.getSiblingFile ("other.wav")));
    }
    link.deleteFile();
    real.deleteRecursively();
}

VM_TEST ("the master level is an undo step and is saved with the project")
{
    Engine engine (manualOptions());
    CHECK (engine.masterGainDb() == 0.0f);
    // the values in between while dragging are not undo steps
    engine.setMasterGainDb (-3.0f);
    engine.setMasterGainDb (-7.5f);
    CHECK (engine.masterGainDb() == -7.5f);
    CHECK (! engine.session().canUndo() && ! engine.isDirty());
    // the end of the drag is one step
    CHECK (engine.commitMasterGainDb (-7.5f));
    CHECK (engine.session().undoName() == "Change Master Level");
    CHECK (engine.isDirty());
    CHECK (! engine.commitMasterGainDb (-7.5f)); // no change, no step
    CHECK (engine.session().undo());
    CHECK (engine.masterGainDb() == 0.0f);
    CHECK (! engine.isDirty());
    CHECK (engine.session().redo());
    CHECK (engine.masterGainDb() == -7.5f);
    // a drag that ends where it started records nothing
    engine.setMasterGainDb (-20.0f);
    CHECK (! engine.commitMasterGainDb (-7.5f));
    CHECK (engine.masterGainDb() == -7.5f);
    // a deferred change (wheel) is committed before an undo, so the undo reverts it and nothing re-applies it later
    CHECK (! engine.commitPendingMasterGainDb());
    engine.setMasterGainDb (-9.0f);
    engine.setMasterGainDb (-10.0f);
    CHECK (engine.commitPendingMasterGainDb());
    CHECK (engine.session().undoName() == "Change Master Level");
    CHECK (engine.session().undo());
    CHECK (engine.masterGainDb() == -7.5f);
    CHECK (! engine.commitPendingMasterGainDb()); // the late commit finds nothing to do and the redo stays
    CHECK (engine.session().canRedo());
    CHECK (engine.session().redo());
    CHECK (engine.masterGainDb() == -10.0f);
    CHECK (engine.session().undo());

    juce::MemoryBlock state;
    engine.saveState (state);
    Engine other (manualOptions());
    CHECK (other.loadState (state.getData(), state.getSize()).wasOk());
    CHECK (other.masterGainDb() == -7.5f);
    CHECK (! other.session().canUndo());
    // other edits do not touch it, a new project resets it
    other.session().perform ("Tempo", [] (Document& d) { d.tempo.tempos = { { 0.0, 100.0 } }; return RenderRanges(); });
    CHECK (other.masterGainDb() == -7.5f);
    other.newProject();
    CHECK (other.masterGainDb() == 0.0f);
}
