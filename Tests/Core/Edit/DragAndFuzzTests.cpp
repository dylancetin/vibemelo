#include "EditTestHelpers.h"
#include <functional>
#include <random>
#include <unordered_set>

using namespace edittest;

namespace
{
    bool sameNotes (const std::vector<Note>& a, const std::vector<Note>& b)
    {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (! notesEqual (a[i], b[i])) return false;
        return true;
    }
}

VM_TEST ("drag: repeated application equals one application")
{
    PitchMove snap;
    snap.snap = PitchSnap::Scale;
    TimeMove grid;
    grid.snap = TimeSnap::Absolute;
    grid.grid = { 8, GridFeel::Straight };
    QuantizeOptions q;
    q.grid = { 4, GridFeel::Straight };
    CorrectPitchOptions cp;

    using Op = std::function<EditResult (Document&, Track&, const Fixture&, double)>;
    const std::vector<Op> ops = {
        [&] (Document& d, Track& t, const Fixture& f, double v) { return movePitch (d, t, { f.a, f.b }, v * 3.0); },
        [&] (Document& d, Track& t, const Fixture& f, double v) { return movePitch (d, t, { f.a, f.b, f.d }, v * 5.0, snap); },
        [&] (Document& d, Track& t, const Fixture& f, double v) { return moveNotes (d.tempo, t, { f.b }, v * 0.8); },
        [&] (Document& d, Track& t, const Fixture& f, double v) { return moveNotes (d.tempo, t, { f.c, f.d }, v * 2.0, grid); },
        [&] (Document&, Track& t, const Fixture& f, double v) { return moveNoteEdge (t, f.a, NoteEdge::End, 1.0 + v); },
        [&] (Document&, Track& t, const Fixture& f, double v) { return stretchNotes (t, { f.a, f.c }, NoteEdge::Start, v); },
        [&] (Document&, Track& t, const Fixture& f, double v) { return moveSeparation (t, f.a, 1.0 + v * 0.9); },
        [&] (Document&, Track& t, const Fixture& f, double v) { return adjustGain (t, { f.a, f.s }, float (v * 20.0)); },
        [&] (Document&, Track& t, const Fixture& f, double v) { return adjustPitchModulation (t, { f.a, f.d }, float (v)); },
        [&] (Document& d, Track& t, const Fixture&, double v) { q.percent = float (std::abs (v) * 100.0); return quantizeTime (d.tempo, t, allNotes (t), q); },
        [&] (Document& d, Track& t, const Fixture&, double v) { cp.centerPercent = float (std::abs (v) * 100.0); cp.driftPercent = 30.0f; return correctPitch (d, t, allNotes (t), cp); },
        [&] (Document&, Track& t, const Fixture&, double v) { LevelingOptions l; l.quietUpPercent = float (std::abs (v) * 100.0); return levelNotes (t, allNotes (t), l); },
    };

    for (std::size_t k = 0; k < ops.size(); ++k)
    {
        Fixture dragged, single;
        dragged.note (dragged.a).detectedRms = single.note (single.a).detectedRms = 0.03f;
        TrackDrag drag (dragged.track());
        double last = 0.0;
        for (int step = 0; step < 60; ++step)
        {
            last = std::sin (step * 0.37) * (0.3 + 0.01 * step); // wanders back and forth, like a mouse
            drag.apply (dragged.track(), [&] (Track& t) { return ops[k] (dragged.doc, t, dragged, last); });
            CHECK_VALID (dragged.doc);
        }
        ops[k] (single.doc, single.track(), single, last);
        if (! sameNotes (dragged.track().notes, single.track().notes))
            vmtest::fail (__FILE__, __LINE__, "drag differs from single application for operation " + std::to_string (k));

        drag.cancel (dragged.track());
        Fixture pristine;
        pristine.note (pristine.a).detectedRms = 0.03f;
        CHECK (sameNotes (dragged.track().notes, pristine.track().notes));
        CHECK (! drag.modified (dragged.track()));
    }
}

VM_TEST ("drag: dirty range covers what the previous step touched")
{
    Fixture f;
    TrackDrag drag (f.track());
    auto r = drag.apply (f.track(), [&] (Track& t) { return moveNotes (f.doc.tempo, t, { f.d }, 1.0); });
    CHECK (r.changed && drag.modified (f.track()));
    CHECK_NEAR (r.dirtyFor (f.trackId)->start, 4.0, 1e-12);
    CHECK_NEAR (r.dirtyFor (f.trackId)->end, 6.0, 1e-12);

    r = drag.apply (f.track(), [&] (Track& t) { return movePitch (f.doc, t, { f.a }, 1.0); });
    CHECK (r.changed);
    CHECK_NEAR (r.dirtyFor (f.trackId)->start, 0.0, 1e-12); // the new change
    CHECK_NEAR (r.dirtyFor (f.trackId)->end, 6.0, 1e-12);   // and D, which went back
    CHECK_NEAR (f.note (f.d).start, 4.0, 1e-12);

    r = drag.apply (f.track(), [&] (Track& t) { return movePitch (f.doc, t, { f.a }, 0.0); });
    CHECK (r.changed && ! drag.modified (f.track())); // back at the start: A must be rendered again
    CHECK_NEAR (r.dirtyFor (f.trackId)->end, 1.0, 1e-12);
    r = drag.apply (f.track(), [&] (Track& t) { return movePitch (f.doc, t, { f.a }, 0.0); });
    CHECK (! r.changed && r.dirty.empty());

    // snapshots
    const auto snap = takeSnapshot (f.track());
    deleteNotes (f.track(), { f.b });
    setGain (f.track(), { f.d }, 3.0f);
    r = restoreSnapshot (f.track(), snap);
    CHECK (r.changed && f.track().notes.size() == 5);
    CHECK_NEAR (r.dirty[0].start, 1.0, 1e-12);
    CHECK_NEAR (r.dirty[0].end, 5.0, 1e-12);
    CHECK (! restoreSnapshot (f.track(), snap).changed);
}

VM_TEST ("drag: document drags cover tempo, chords and several tracks")
{
    Fixture f, single;
    for (auto* fx : { &f, &single })
    {
        const TrackId second = addTrack (fx->doc, "Second");
        fx->doc.findTrack (second)->notes.push_back (makeNote (fx->doc, 2.0, 3.0, 55.0f));
        setChord (fx->doc, 0.0, 4.0, "C");
        setChord (fx->doc, 4.0, 8.0, "G");
    }
    const Document original = f.doc;

    DocumentDrag drag (f.doc);
    EditResult r;
    for (double bpm : { 100.0, 87.5, 140.0, 61.0 })
    {
        r = drag.apply (f.doc, [&] (Document& d) { return setConstantTempo (d, bpm, NoteTiming::KeepMusicalPosition); });
        CHECK (r.changed && r.dirty.size() == 2);
        CHECK_VALID (f.doc);
    }
    setConstantTempo (single.doc, 61.0, NoteTiming::KeepMusicalPosition);
    for (std::size_t i = 0; i < f.doc.tracks.size(); ++i) CHECK (sameNotes (f.doc.tracks[i].notes, single.doc.tracks[i].notes));
    CHECK_NEAR (f.doc.tempo.tempos[0].bpm, 61.0, 1e-12);
    CHECK (drag.modified (f.doc));

    r = drag.apply (f.doc, [&] (Document& d) { return moveChordEnd (d, 0, 2.0); });
    CHECK (r.changed);                             // tempo and notes went back, chord boundary moved
    CHECK (r.dirty.size() == 2);
    CHECK_NEAR (f.doc.tempo.tempos[0].bpm, 120.0, 1e-12);
    CHECK_NEAR (f.doc.chords[1].startBeat, 2.0, 1e-12);
    r = drag.apply (f.doc, [&] (Document& d) { return moveChordEnd (d, 0, 3.0); });
    CHECK (r.changed && r.dirty.empty());
    CHECK_NEAR (f.doc.chords[1].startBeat, 3.0, 1e-12);

    r = drag.cancel (f.doc);
    CHECK (r.changed && ! drag.modified (f.doc));
    CHECK_NEAR (f.doc.chords[1].startBeat, 4.0, 1e-12);
    for (std::size_t i = 0; i < f.doc.tracks.size(); ++i) CHECK (sameNotes (f.doc.tracks[i].notes, original.tracks[i].notes));
    CHECK (! drag.cancel (f.doc).changed);
}

VM_TEST ("validation reports broken invariants")
{
    Fixture f;
    CHECK (validateDocument (f.doc).empty());
    auto broken = f.doc;
    broken.tracks[0].notes[1].start = 0.5; // overlaps A
    CHECK (! validateDocument (broken).empty());
    broken = f.doc;
    std::swap (broken.tracks[0].notes[0], broken.tracks[0].notes[3]);
    CHECK (! validateDocument (broken).empty());
    broken = f.doc;
    broken.tracks[0].notes[2].id = broken.tracks[0].notes[0].id;
    CHECK (! validateDocument (broken).empty());
    broken = f.doc;
    broken.tracks[0].notes[0].timeHandles = { { 0.5, 0.6 }, { 0.4, 0.7 } };
    CHECK (! validateDocument (broken).empty());
    broken = f.doc;
    broken.tracks[0].notes[0].gainDb = std::nanf ("");
    CHECK (! validateDocument (broken).empty());
    broken = f.doc;
    broken.tracks[0].notes[4].end = 4.0;
    CHECK (! validateDocument (broken).empty());
    broken = f.doc;
    broken.tempo.tempos.push_back ({ 0.0, 90.0 });
    CHECK (! validateDocument (broken).empty());
    broken = f.doc;
    broken.chords.push_back (ChordEvent {});
    CHECK (! validateDocument (broken).empty());
}

namespace
{
    void fuzzInvariants (unsigned seed, int iterations);
}

VM_TEST ("fuzz: invariants hold after thousands of random edits")
{
    for (unsigned seed : { 20261212u, 1u, 99u, 31337u }) fuzzInvariants (seed, 5000);
}

namespace
{
void fuzzInvariants (unsigned seed, int iterations)
{
    std::mt19937 rng (seed);
    const auto uniform = [&] (double lo, double hi) { return std::uniform_real_distribution<double> (lo, hi) (rng); };
    const auto pick = [&] (int n) { return int (rng() % (unsigned) n); };

    Document doc;
    const TrackId trackA = addTrack (doc, "A");
    const TrackId trackB = addTrack (doc, "B");
    for (TrackId id : { trackA, trackB })
    {
        auto& t = *doc.findTrack (id);
        double time = 0.0;
        for (int i = 0; i < 40; ++i)
        {
            const double len = uniform (0.05, 0.8);
            const auto kind = pick (6) == 0 ? NoteKind::Sibilant : pick (15) == 0 ? NoteKind::Noise : NoteKind::Pitched;
            t.notes.push_back (makeNote (doc, time, time + len, float (uniform (48.0, 72.0)), kind));
            t.notes.back().detectedRms = float (uniform (0.01, 0.3));
            time += len + (pick (3) == 0 ? uniform (0.01, 0.5) : 0.0); // mostly joined, some gaps
        }
    }

    Clipboard clipboard;
    const PitchSnap snaps[] = { PitchSnap::Off, PitchSnap::Semitone, PitchSnap::Scale, PitchSnap::ChordTones, PitchSnap::ChordScale };
    const char* symbols[] = { "C", "Am7", "F/A", "G7", "Bdim", "E7b9", "Dsus4", "Ebmaj7#11" };
    const char* tunings[] = { "Equal Temperament", "Just Intonation", "Pythagorean", "Werckmeister III" };
    int changedCount = 0;

    for (int iter = 0; iter < iterations; ++iter)
    {
        auto& t = doc.tracks[(std::size_t) pick (2)];
        const double extent = std::max (10.0, doc.endTime());

        // a random selection: a few random ids, sometimes a contiguous run, sometimes unknown ids
        NoteIds ids;
        if (! t.notes.empty())
        {
            if (pick (3) == 0)
            {
                const auto first = (std::size_t) pick (int (t.notes.size()));
                for (std::size_t i = first; i < std::min (t.notes.size(), first + 1 + (std::size_t) pick (6)); ++i) ids.push_back (t.notes[i].id);
            }
            else
                for (int i = 0, n = 1 + pick (4); i < n; ++i) ids.push_back (t.notes[(std::size_t) pick (int (t.notes.size()))].id);
        }
        if (pick (20) == 0) ids.push_back (987654321);
        const NoteId one = ids.empty() ? 0 : ids.front();
        const Note* oneNote = t.findNote (one);
        const double inside = oneNote != nullptr ? uniform (oneNote->start - 0.05, oneNote->end + 0.05) : uniform (0.0, extent);
        const Grid grid { 1 << pick (7), GridFeel (pick (3)) };

        EditResult r;
        switch (pick (40))
        {
            case 0: { PitchMove o; o.snap = snaps[pick (5)]; o.snapEachNote = pick (2) == 0; o.anchor = one;
                      r = movePitch (doc, t, ids, uniform (-7.0, 7.0), o); break; }
            case 1: r = setPitch (t, ids, uniform (-10.0, 140.0)); break;
            case 2: r = nudgePitch (doc, t, ids, pick (7) - 3, snaps[pick (5)]); break;
            case 3: r = adjustPitchModulation (t, ids, float (uniform (-3.0, 3.0))); break;
            case 4: r = setPitchDrift (t, ids, float (uniform (-6.0, 6.0))); break;
            case 5: r = adjustFormantShift (t, ids, float (uniform (-30.0, 30.0))); break;
            case 6: r = adjustGain (t, ids, float (uniform (-40.0, 40.0))); break;
            case 7: r = setFadeIn (t, ids, float (uniform (-0.1, 1.0))); break;
            case 8: r = setFadeOut (t, ids, float (uniform (-0.1, 1.0))); break;
            case 9: r = toggleMuted (t, ids); break;
            case 10: r = adjustAttackSpeed (t, ids, float (uniform (-1.5, 1.5))); break;
            case 11: r = setNoteKind (t, ids, NoteKind (pick (3))); break;
            case 12: case 13: { TimeMove o; o.snap = TimeSnap (pick (3)); o.grid = grid; o.anchor = one; o.stretchNeighbours = pick (3) != 0;
                      r = moveNotes (doc.tempo, t, ids, uniform (-2.0, 2.0), o); break; }
            case 14: case 15: r = stretchNotes (t, ids, NoteEdge (pick (2)), inside + uniform (-1.0, 1.0), pick (2) == 0); break;
            case 16: r = moveNoteEdge (t, one, NoteEdge (pick (2)), inside, pick (2) == 0); break;
            case 17: r = addTimeHandle (t, one, inside); break;
            case 18: r = moveTimeHandle (t, one, pick (3), inside); break;
            case 19: r = pick (2) == 0 ? removeTimeHandle (t, one, pick (3)) : clearTimeHandles (t, ids); break;
            case 20: case 21: r = splitNote (doc, t.id, one, inside); break;
            case 22: case 23: r = mergeNotes (t, ids); break;
            case 24: case 25: r = moveSeparation (t, one, inside + uniform (-0.3, 0.3)); break;
            case 26: if (t.notes.size() > 25) r = deleteNotes (t, ids); break;
            case 27: { const double a = uniform (0.0, extent); if (t.notes.size() > 25) r = clearRange (doc, t.id, a, a + uniform (0.0, 0.6)); break; }
            case 28: if (pick (2) == 0) clipboard = copyNotes (t, ids); else if (t.notes.size() > 25) r = cutNotes (t, ids, clipboard); break;
            case 29: if (t.notes.size() < 80) r = pasteNotes (doc, t.id, clipboard, uniform (-1.0, extent + 1.0)); break;
            case 30: r = resetEdits (t, ids, 1u << pick (10)); break;
            case 31: r = resetEdits (t, ids, pick (4) == 0 ? unsigned (Reset::All) : unsigned (Reset::Timing | Reset::TimeHandles)); break;
            case 32: { CorrectPitchOptions o; o.centerPercent = float (uniform (-20.0, 130.0)); o.driftPercent = float (uniform (0.0, 100.0));
                       o.snap = snaps[pick (5)]; o.includeHandEdited = pick (2) == 0; r = correctPitch (doc, t, ids, o); break; }
            case 33: case 34: { QuantizeOptions o; o.grid = grid; o.percent = float (uniform (0.0, 120.0));
                       r = quantizeTime (doc.tempo, t, pick (3) == 0 ? allNotes (t) : ids, o); break; }
            case 35: { LevelingOptions o; o.quietUpPercent = float (uniform (0.0, 100.0)); o.loudDownPercent = float (uniform (0.0, 100.0));
                       r = levelNotes (t, ids, o); r.merge (setSibilantBalance (t, ids, float (uniform (-1.2, 1.2)))); break; }
            case 36: // tempo map
                switch (pick (6))
                {
                    case 0: r = setConstantTempo (doc, uniform (40.0, 220.0), NoteTiming (pick (2))); break;
                    case 1: if (doc.tempo.tempos.size() < 8) r = insertTempoChange (doc, uniform (0.0, 60.0), uniform (40.0, 220.0), NoteTiming (pick (2))); break;
                    case 2: r = moveTempoChange (doc, pick (8), uniform (0.0, 60.0), NoteTiming (pick (2))); break;
                    case 3: r = removeTempoChange (doc, pick (8), NoteTiming (pick (2))); break;
                    case 4: r = setTimeSignature (doc, pick (20), 1 + pick (12), 1 << pick (5)); break;
                    default: r = removeTimeSignature (doc, pick (20)); break;
                }
                break;
            case 37: // key, tuning
                switch (pick (5))
                {
                    case 0: r = setKey (doc, pick (12), scalePresets()[(std::size_t) pick (int (scalePresets().size()))].name); break;
                    case 1: r = setTuningPreset (doc, tunings[pick (4)], pick (12)); break;
                    case 2: r = setReferencePitch (doc, uniform (400.0, 460.0)); break;
                    case 3: r = setScaleDegree (doc, 1 + pick (6), float (uniform (0.0, 1200.0))); break;
                    default: r = transposeKeyAndChords (doc, pick (25) - 12); break;
                }
                break;
            case 38: // chord track
                switch (pick (7))
                {
                    case 0: case 1: { const double a = uniform (0.0, 60.0); r = setChord (doc, a, a + uniform (0.0, 8.0), symbols[pick (8)]); break; }
                    case 2: r = splitChord (doc, pick (10), uniform (0.0, 60.0)); break;
                    case 3: r = mergeChords (doc, pick (10), pick (10)); break;
                    case 4: r = moveChordStart (doc, pick (10), uniform (-5.0, 65.0)); break;
                    case 5: r = moveChordEnd (doc, pick (10), uniform (-5.0, 65.0)); break;
                    default: r = pick (4) == 0 ? removeChord (doc, pick (10)) : replaceChord (doc, pick (10), symbols[pick (8)]); break;
                }
                break;
            default: // tracks
                switch (pick (4))
                {
                    case 0: r = setTrackOffset (doc, t.id, uniform (-1.0, 3.0)); break;
                    case 1: r = moveTrack (doc, t.id, pick (3)); break;
                    case 2: r = setTrackGain (doc, t.id, float (uniform (-120.0, 40.0))); r.merge (setTrackPan (doc, t.id, float (uniform (-2.0, 2.0)))); break;
                    default: r = setTrackSolo (doc, t.id, pick (2) == 0, pick (2) == 0); break;
                }
                break;
        }

        changedCount += r.changed ? 1 : 0;
        const auto problem = validateDocument (doc);
        if (! problem.empty())
        {
            vmtest::fail (__FILE__, __LINE__, "after edit " + std::to_string (iter) + ": " + problem);
            return;
        }
        // the result must be self-consistent: dirty ranges are finite, ordered and belong to existing tracks
        for (const auto& d : r.dirty)
            if (! std::isfinite (d.start) || ! std::isfinite (d.end) || d.end < d.start || doc.findTrack (d.track) == nullptr)
            {
                vmtest::fail (__FILE__, __LINE__, "bad dirty range after edit " + std::to_string (iter));
                return;
            }
        if (! r.changed && ! r.dirty.empty())
        {
            vmtest::fail (__FILE__, __LINE__, "unchanged result with a dirty range after edit " + std::to_string (iter));
            return;
        }
        for (NoteId id : r.created)
        {
            bool found = false;
            for (const auto& track : doc.tracks) found = found || track.findNote (id) != nullptr;
            if (! found)
            {
                vmtest::fail (__FILE__, __LINE__, "created id missing after edit " + std::to_string (iter));
                return;
            }
        }
    }
    CHECK (changedCount > iterations / 3); // the fuzz really edits, it does not just bounce off
    CHECK (doc.tracks[0].notes.size() > 5 && doc.tracks[1].notes.size() > 5);
    std::printf ("  fuzz: %d of %d edits changed the document; %zu + %zu notes at the end\n", changedCount, iterations,
                 doc.tracks[0].notes.size(), doc.tracks[1].notes.size());
}
}

VM_TEST ("fuzz: an unchanged result means an untouched document")
{
    // operations that report "nothing changed" must really leave every note as it was
    std::mt19937 rng (7u);
    const auto uniform = [&] (double lo, double hi) { return std::uniform_real_distribution<double> (lo, hi) (rng); };
    const auto pick = [&] (int n) { return int (rng() % (unsigned) n); };
    int unchanged = 0;
    for (int iter = 0; iter < 1500; ++iter)
    {
        Fixture f;
        auto& t = f.track();
        const NoteId all[] = { f.a, f.b, f.c, f.s, f.d, 4242 };
        NoteIds ids { all[pick (6)], all[pick (6)] };
        const auto before = t.notes;
        EditResult r;
        switch (pick (12))
        {
            case 0: r = movePitch (f.doc, t, ids, pick (3) == 0 ? 0.0 : uniform (-1.0, 1.0)); break;
            case 1: r = moveNotes (f.doc.tempo, t, ids, uniform (-0.5, 0.5)); break;
            case 2: r = stretchNotes (t, ids, NoteEdge (pick (2)), uniform (-1.0, 6.0), pick (2) == 0); break;
            case 3: r = splitNote (f.doc, f.trackId, ids[0], uniform (0.0, 5.0)); break;
            case 4: r = mergeNotes (t, ids); break;
            case 5: r = moveSeparation (t, ids[0], uniform (0.0, 5.0)); break;
            case 6: r = resetEdits (t, ids); break;
            case 7: { QuantizeOptions o; o.grid = { 4, GridFeel::Straight }; o.percent = float (uniform (0.0, 100.0)); r = quantizeTime (f.doc.tempo, t, ids, o); break; }
            case 8: { CorrectPitchOptions o; r = correctPitch (f.doc, t, ids, o); break; }
            case 9: r = clearRange (f.doc, f.trackId, uniform (0.0, 5.0), uniform (0.0, 5.0)); break;
            case 10: r = moveTimeHandle (t, ids[0], 0, uniform (0.0, 5.0)); break;
            default: r = setGain (t, ids, pick (2) == 0 ? 0.0f : -3.0f); break;
        }
        const bool same = sameNotes (before, t.notes);
        if (! r.changed)
        {
            ++unchanged;
            if (! same)
            {
                vmtest::fail (__FILE__, __LINE__, "result says unchanged but notes differ, iteration " + std::to_string (iter));
                return;
            }
        }
        else if (! same && r.dirtyFor (f.trackId) != nullptr)
        {
            // every note that differs lies inside the dirty range
            double a = 0.0, b = 0.0;
            diffRange (before, t.notes, a, b);
            const auto* d = r.dirtyFor (f.trackId);
            if (a < d->start - 1e-9 || b > d->end + 1e-9)
            {
                vmtest::fail (__FILE__, __LINE__, "dirty range does not cover the change, iteration " + std::to_string (iter));
                return;
            }
        }
    }
    CHECK (unchanged > 50);
}
