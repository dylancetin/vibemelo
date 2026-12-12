#include "EditTestHelpers.h"

using namespace edittest;

VM_TEST ("correct pitch: centre, drift, snap modes, hand-tuned notes")
{
    Fixture f;
    CorrectPitchOptions o;
    auto r = correctPitch (f.doc, f.track(), allNotes (f.track()), o);
    CHECK (r.changed && r.index == 0);
    CHECK_NEAR (f.note (f.a).pitch(), 60.0, 1e-5);
    CHECK_NEAR (f.note (f.b).pitch(), 62.0, 1e-5);
    CHECK_NEAR (f.note (f.c).pitch(), 64.0, 1e-5);
    CHECK (! f.note (f.a).pitchEditedByHand);
    CHECK (f.note (f.s).pitchShift == 0.0f);
    CHECK_NEAR (r.dirty[0].start, 0.0, 1e-12);
    CHECK_NEAR (r.dirty[0].end, 2.0, 1e-12); // C and D were already in tune
    CHECK (! correctPitch (f.doc, f.track(), allNotes (f.track()), o).changed);

    Fixture g;
    o.centerPercent = 50.0f;
    o.driftPercent = 40.0f;
    correctPitch (g.doc, g.track(), { g.a }, o);
    CHECK_NEAR (g.note (g.a).pitch(), 60.15, 1e-5);
    CHECK_NEAR (g.note (g.a).pitchDrift, 0.6, 1e-6);
    correctPitch (g.doc, g.track(), { g.a }, o); // relative to the current state
    CHECK_NEAR (g.note (g.a).pitch(), 60.075, 1e-5);
    CHECK_NEAR (g.note (g.a).pitchDrift, 0.36, 1e-6);
    o.centerPercent = 0.0f;
    o.driftPercent = 0.0f;
    CHECK (! correctPitch (g.doc, g.track(), allNotes (g.track()), o).changed);

    // hand-tuned notes are left alone unless included
    Fixture h;
    movePitch (h.doc, h.track(), { h.a }, 0.1); // 60.4, by hand
    o = {};
    r = correctPitch (h.doc, h.track(), { h.a, h.b }, o);
    CHECK (r.index == 1);
    CHECK_NEAR (h.note (h.a).pitch(), 60.4, 1e-5);
    CHECK_NEAR (h.note (h.b).pitch(), 62.0, 1e-5);
    o.includeHandEdited = true;
    r = correctPitch (h.doc, h.track(), { h.a, h.b }, o);
    CHECK (r.index == 0);
    CHECK_NEAR (h.note (h.a).pitch(), 60.0, 1e-5);
    CHECK (h.note (h.a).pitchEditedByHand); // the macro does not clear the flag either

    // key and chords
    Fixture k;
    k.note (k.a).detectedPitch = 61.4f;
    k.note (k.b).detectedPitch = 65.2f;
    o = {};
    o.snap = PitchSnap::Scale;
    correctPitch (k.doc, k.track(), { k.a }, o);
    CHECK_NEAR (k.note (k.a).pitch(), 62.0, 1e-5);
    k.doc.chords.push_back (*parseChord ("C"));
    k.doc.chords[0].startBeat = 0.0;
    k.doc.chords[0].endBeat = 8.0;
    o.snap = PitchSnap::ChordTones;
    correctPitch (k.doc, k.track(), { k.b }, o); // F over a C chord at 1 s -> E
    CHECK_NEAR (k.note (k.b).pitch(), 64.0, 1e-5);

    // a tuning other than equal temperament
    Fixture j;
    j.doc.tuning = makeTuning ("Just Intonation", 0, 432.0);
    o = {};
    o.snap = PitchSnap::Scale;
    correctPitch (j.doc, j.track(), { j.c }, o);
    const double e4 = tunedPitch (j.doc.tuning, 64);
    const double d4 = tunedPitch (j.doc.tuning, 62);
    CHECK (std::abs (double (j.note (j.c).pitch()) - e4) < 1e-4 || std::abs (double (j.note (j.c).pitch()) - d4) < 1e-4);
    CHECK_NEAR (j.note (j.c).pitch(), snapPitch (j.doc, 64.0, PitchSnap::Scale), 1e-4);
    CHECK_VALID (j.doc);
}

namespace
{
    struct QFixture
    {
        Document doc;
        TrackId trackId = 0;
        std::vector<NoteId> ids;
        QFixture (std::initializer_list<std::pair<double, double>> spans)
        {
            trackId = addTrack (doc, "Q");
            for (const auto& s : spans)
            {
                track().notes.push_back (makeNote (doc, s.first, s.second));
                ids.push_back (track().notes.back().id);
            }
        }
        Track& track() { return *doc.findTrack (trackId); }
        Note& n (std::size_t i) { return *track().findNote (ids[i]); }
    };
    const Grid kQuarter { 4, GridFeel::Straight }; // 0.5 s at 120 bpm
}

VM_TEST ("quantize: separate notes move to the grid and keep their length")
{
    QFixture f ({ { 0.1, 0.4 }, { 0.6, 0.9 } });
    QuantizeOptions o;
    o.grid = kQuarter;
    auto r = quantizeTime (f.doc.tempo, f.track(), f.ids, o);
    CHECK (r.changed);
    CHECK_NEAR (f.n (0).start, 0.0, 1e-12);
    CHECK_NEAR (f.n (0).end, 0.3, 1e-12);
    CHECK_NEAR (f.n (1).start, 0.5, 1e-12);
    CHECK_NEAR (f.n (1).end, 0.8, 1e-12);
    CHECK_NEAR (r.dirty[0].start, 0.0, 1e-12);
    CHECK_NEAR (r.dirty[0].end, 0.9, 1e-12);
    CHECK (! quantizeTime (f.doc.tempo, f.track(), f.ids, o).changed);
    CHECK_VALID (f.doc);

    QFixture g ({ { 0.1, 0.4 }, { 0.6, 0.9 } });
    o.percent = 50.0f;
    quantizeTime (g.doc.tempo, g.track(), g.ids, o);
    CHECK_NEAR (g.n (0).start, 0.05, 1e-12);
    CHECK_NEAR (g.n (0).end, 0.35, 1e-12);
    CHECK_NEAR (g.n (1).start, 0.55, 1e-12);
    o.percent = 0.0f;
    CHECK (! quantizeTime (g.doc.tempo, g.track(), g.ids, o).changed);
}

VM_TEST ("quantize: joined notes stay joined, unselected notes keep their starts")
{
    QFixture f ({ { 0.1, 0.55 }, { 0.55, 1.1 }, { 1.1, 1.45 } });
    QuantizeOptions o;
    o.grid = kQuarter;
    quantizeTime (f.doc.tempo, f.track(), f.ids, o);
    CHECK_NEAR (f.n (0).start, 0.0, 1e-12);
    CHECK_NEAR (f.n (0).end, 0.5, 1e-12);
    CHECK_NEAR (f.n (1).start, 0.5, 1e-12);
    CHECK_NEAR (f.n (1).end, 1.0, 1e-12);
    CHECK_NEAR (f.n (2).start, 1.0, 1e-12);
    CHECK_NEAR (f.n (2).end, 1.35, 1e-12); // free end: keeps its length
    CHECK_VALID (f.doc);

    QFixture g ({ { 0.1, 0.55 }, { 0.55, 1.1 }, { 1.1, 1.45 } });
    quantizeTime (g.doc.tempo, g.track(), { g.ids[1] }, o); // only the middle note
    CHECK_NEAR (g.n (0).start, 0.1, 1e-12);
    CHECK_NEAR (g.n (0).end, 0.5, 1e-12);  // its end is the middle note's start
    CHECK_NEAR (g.n (1).start, 0.5, 1e-12);
    CHECK_NEAR (g.n (1).end, 1.1, 1e-12);  // the third note's start is not selected: fixed
    CHECK_NEAR (g.n (2).start, 1.1, 1e-12);
    CHECK_VALID (g.doc);
}

VM_TEST ("quantize: no overlaps, no reordering, obstacles respected")
{
    // both want the grid line at 0.5: the second is pushed behind the first, keeping its length
    QFixture f ({ { 0.26, 0.36 }, { 0.40, 0.50 } });
    QuantizeOptions o;
    o.grid = kQuarter;
    quantizeTime (f.doc.tempo, f.track(), f.ids, o);
    CHECK_NEAR (f.n (0).start, 0.5, 1e-12);
    CHECK_NEAR (f.n (0).end, 0.6, 1e-12);
    CHECK_NEAR (f.n (1).start, 0.6, 1e-12);
    CHECK_NEAR (f.n (1).end, 0.7, 1e-12);
    CHECK_VALID (f.doc);

    // an unselected note in the way: the quantized note stops at it
    QFixture g ({ { 0.0, 0.48 }, { 0.49, 0.8 } });
    o.grid = { 2, GridFeel::Straight }; // 1 s: the second note wants to go to 0
    quantizeTime (g.doc.tempo, g.track(), { g.ids[1] }, o);
    CHECK_NEAR (g.n (0).end, 0.48, 1e-12);
    CHECK_NEAR (g.n (1).start, 0.48, 1e-12);
    CHECK_NEAR (g.n (1).end, 0.79, 1e-12);
    CHECK_VALID (g.doc);

    // pushed against a fixed note on the right: squeezed, but not below a quarter of its length
    QFixture h ({ { 0.30, 0.70 }, { 0.72, 1.2 } });
    o.grid = kQuarter;
    quantizeTime (h.doc.tempo, h.track(), { h.ids[0] }, o); // start 0.3 -> 0.5, end would be 0.9 but 0.72 is taken
    CHECK_NEAR (h.n (0).start, 0.5, 1e-12);
    CHECK_NEAR (h.n (0).end, 0.72, 1e-12);
    QFixture k ({ { 0.30, 0.50 }, { 0.50, 1.2 } });
    k.n (0).start = 0.45; // a 50 ms note in front of a fixed one, wanting to move right onto 0.5
    k.n (0).srcStart = 0.45;
    quantizeTime (k.doc.tempo, k.track(), { k.ids[0] }, o);
    CHECK (k.n (0).duration() >= 0.0125 - 1e-12);
    CHECK_NEAR (k.n (0).end, 0.5, 1e-12);
    CHECK_VALID (k.doc);
}

VM_TEST ("quantize: sibilants travel with the note they lead into")
{
    QFixture f ({ { 0.9, 1.1 }, { 1.1, 1.6 } });
    f.n (0).kind = NoteKind::Sibilant;
    QuantizeOptions o;
    o.grid = kQuarter;
    quantizeTime (f.doc.tempo, f.track(), f.ids, o);
    CHECK_NEAR (f.n (1).start, 1.0, 1e-12); // the vowel is on the beat
    CHECK_NEAR (f.n (0).start, 0.8, 1e-12); // the consonant keeps its lead
    CHECK_NEAR (f.n (0).end, 1.0, 1e-12);
    CHECK_NEAR (f.n (1).end, 1.5, 1e-12);
    CHECK_VALID (f.doc);

    // across a tempo change the grid is in beats
    QFixture g ({ { 2.3, 2.6 } });
    insertTempoChange (g.doc, 4.0, 60.0, NoteTiming::KeepSeconds); // from 2 s on a quarter lasts 1 s
    quantizeTime (g.doc.tempo, g.track(), g.ids, o);
    CHECK_NEAR (g.n (0).start, 2.0, 1e-12);
    QFixture h ({ { 2.6, 2.9 } });
    insertTempoChange (h.doc, 4.0, 60.0, NoteTiming::KeepSeconds);
    quantizeTime (h.doc.tempo, h.track(), h.ids, o);
    CHECK_NEAR (h.n (0).start, 3.0, 1e-12);
}

VM_TEST ("leveling and sibilant balance")
{
    Fixture f;
    f.note (f.a).detectedRms = 0.05f;
    f.note (f.b).detectedRms = 0.1f;
    f.note (f.c).detectedRms = 0.2f;
    f.note (f.d).detectedRms = 0.1f;
    f.note (f.s).detectedRms = 0.01f;
    const auto all = allNotes (f.track());
    double typical = 0.0;
    CHECK (typicalLevelDb (f.track(), all, typical));
    CHECK_NEAR (typical, -20.0, 1e-4);

    LevelingOptions o;
    CHECK (! levelNotes (f.track(), all, o).changed);
    o.quietUpPercent = 100.0f;
    auto r = levelNotes (f.track(), all, o);
    CHECK (r.changed);
    CHECK_NEAR (f.note (f.a).gainDb, 6.0206, 1e-3);
    CHECK_NEAR (f.note (f.c).gainDb, 0.0, 1e-6);
    CHECK_NEAR (f.note (f.s).gainDb, 0.0, 1e-6);
    CHECK_NEAR (r.dirty[0].end, 1.0, 1e-12);
    o.quietUpPercent = 0.0f;
    o.loudDownPercent = 50.0f;
    levelNotes (f.track(), all, o);
    CHECK_NEAR (f.note (f.c).gainDb, -3.0103, 1e-3);
    CHECK_NEAR (f.note (f.a).gainDb, 6.0206, 1e-3);
    CHECK (! typicalLevelDb (f.track(), { f.s }, typical));
    CHECK (! levelNotes (f.track(), { f.s }, o).changed);

    r = setSibilantBalance (f.track(), all, -0.5f);
    CHECK (r.changed);
    CHECK_NEAR (f.note (f.s).gainDb, -6.0206, 1e-3);
    CHECK_NEAR (f.note (f.b).gainDb, 0.0, 1e-6);
    CHECK_NEAR (r.dirty[0].start, 3.0, 1e-12);
    setSibilantBalance (f.track(), all, 1.0f);
    CHECK_NEAR (f.note (f.s).gainDb, 12.0, 1e-5);
    setSibilantBalance (f.track(), all, -1.0f);
    CHECK_NEAR (f.note (f.s).gainDb, kMinGainDb, 1e-5);
    setSibilantBalance (f.track(), all, 0.0f);
    CHECK_NEAR (f.note (f.s).gainDb, 0.0, 1e-6);
    CHECK (! setSibilantBalance (f.track(), all, 0.0f).changed);
    CHECK_VALID (f.doc);
}
