#include "EditTestHelpers.h"

using namespace edittest;

VM_TEST ("bars and beats in 4/4")
{
    TempoMap m;
    CHECK_NEAR (beatAtBar (m, 3), 12.0, 1e-12);
    CHECK (barAtBeat (m, 12.0) == 3);
    CHECK (barAtBeat (m, 11.999) == 2);
    CHECK_NEAR (barLengthInBeats (signatureAtBar (m, 7)), 4.0, 1e-12);

    const auto p = barBeatAtBeat (m, 13.5);
    CHECK (p.bar == 3 && p.beat == 1);
    CHECK_NEAR (p.tick, 480.0, 1e-9);
    CHECK_EQ_STR (formatBarBeat (p), "4.2.480");
    CHECK_EQ_STR (formatBarBeat (p, false), "4.2");
    CHECK_NEAR (beatOf (m, p), 13.5, 1e-12);
    CHECK_EQ_STR (formatBarBeat (barBeatAtBeat (m, 0.0)), "1.1.000");
    CHECK_NEAR (secondsOf (m, BarBeat { 2, 0, 0.0 }), 4.0, 1e-12); // 120 bpm
    CHECK_EQ_STR (formatBarBeat (barBeatAtSeconds (m, 4.25)), "3.1.480");
}

VM_TEST ("bars and beats across time signature changes")
{
    TempoMap m;
    m.signatures = { { 0, 4, 4 }, { 2, 3, 4 }, { 4, 6, 8 }, { 6, 7, 8 } };
    // bar starts: 0, 4, 8, 11, 14, 17, 20, 23.5
    const double starts[] = { 0.0, 4.0, 8.0, 11.0, 14.0, 17.0, 20.0, 23.5, 27.0 };
    for (int bar = 0; bar < 9; ++bar)
    {
        CHECK_NEAR (beatAtBar (m, bar), starts[bar], 1e-12);
        CHECK (barAtBeat (m, starts[bar]) == bar);
        CHECK (barAtBeat (m, starts[bar] + 0.01) == bar);
        if (bar > 0) CHECK (barAtBeat (m, starts[bar] - 0.01) == bar - 1);
    }
    CHECK (signatureAtBar (m, 1).numerator == 4);
    CHECK (signatureAtBar (m, 3).numerator == 3);
    CHECK (signatureAtBar (m, 5).denominator == 8);
    CHECK (signatureAtBar (m, 100).numerator == 7);
    CHECK_NEAR (barLengthInBeats (signatureAtBar (m, 6)), 3.5, 1e-12);

    // bar 5 (zero-based 4) is 6/8: 1.25 quarters in = third eighth plus a sixteenth
    const auto p = barBeatAtBeat (m, 15.25);
    CHECK (p.bar == 4 && p.beat == 2);
    CHECK_NEAR (p.tick, 240.0, 1e-9);
    CHECK_EQ_STR (formatBarBeat (p), "5.3.240");
    CHECK_EQ_STR (formatBarBeat (barBeatAtBeat (m, 10.0)), "3.3.000"); // 3/4 bar
    CHECK_EQ_STR (formatBarBeat (barBeatAtBeat (m, 26.5)), "8.7.000"); // last eighth of the 7/8 bar

    for (double beat = -9.0; beat < 40.0; beat += 0.173)
    {
        const auto pos = barBeatAtBeat (m, beat);
        CHECK_NEAR (beatOf (m, pos), beat, 1e-9);
        CHECK (pos.beat >= 0 && pos.beat < signatureAtBar (m, pos.bar).numerator);
        CHECK (pos.tick >= 0.0);
    }

    // before project start the first signature continues backwards
    CHECK (barAtBeat (m, -0.5) == -1);
    CHECK_NEAR (beatAtBar (m, -2), -8.0, 1e-12);
    CHECK_EQ_STR (formatBarBeat (barBeatAtBeat (m, -0.5)), "0.4.480");
}

VM_TEST ("bars and beats across tempo changes")
{
    TempoMap m;
    m.tempos = { { 0.0, 120.0 }, { 8.0, 60.0 }, { 12.0, 240.0 } };
    m.signatures = { { 0, 4, 4 }, { 3, 3, 4 } };
    CHECK_NEAR (secondsOf (m, BarBeat { 2, 0, 0.0 }), 4.0, 1e-12);
    CHECK_NEAR (secondsOf (m, BarBeat { 3, 0, 0.0 }), 8.0, 1e-12);
    CHECK_NEAR (secondsOf (m, BarBeat { 4, 0, 0.0 }), 8.75, 1e-12);
    CHECK_EQ_STR (formatBarBeat (barBeatAtSeconds (m, 6.0)), "3.3.000");
    CHECK_EQ_STR (formatBarBeat (m, 6.0), "3.3.000");
    CHECK_EQ_STR (formatBarBeat (m, 5.9999999), "3.3.000");   // rounds to the tick instead of showing 3.2.959
    CHECK_EQ_STR (formatBarBeat (m, 8.25), "4.2.000");
    CHECK_EQ_STR (formatBarBeat (m, 8.25, false), "4.2");
    for (double s = 0.0; s < 12.0; s += 0.31)
        CHECK_NEAR (secondsOf (m, barBeatAtSeconds (m, s)), s, 1e-9);
}

VM_TEST ("position text parsing and time formatting")
{
    auto p = parseBarBeat ("12.3.240");
    CHECK (p && p->bar == 11 && p->beat == 2 && p->tick == 240.0);
    p = parseBarBeat ("5");
    CHECK (p && p->bar == 4 && p->beat == 0 && p->tick == 0.0);
    p = parseBarBeat (" 7 . 2 ");
    CHECK (p && p->bar == 6 && p->beat == 1);
    CHECK (! parseBarBeat ("x"));
    CHECK (! parseBarBeat (""));
    CHECK (! parseBarBeat ("1.0"));
    CHECK (! parseBarBeat ("1.2.3.4"));
    CHECK (! parseBarBeat ("3."));
    TempoMap m;
    CHECK_EQ_STR (formatBarBeat (*parseBarBeat ("12.3.240")), "12.3.240");
    CHECK_NEAR (beatOf (m, *parseBarBeat ("2.3.480")), 6.5, 1e-12);

    CHECK_EQ_STR (formatSeconds (62.345), "1:02.345");
    CHECK_EQ_STR (formatSeconds (0.0), "0:00.000");
    CHECK_EQ_STR (formatSeconds (-1.5), "-0:01.500");
    CHECK_EQ_STR (formatSeconds (3599.9996), "60:00.000");
}

VM_TEST ("grid values")
{
    CHECK_NEAR ((Grid { 16, GridFeel::Straight }).lengthInBeats(), 0.25, 1e-12);
    CHECK_NEAR ((Grid { 1, GridFeel::Straight }).lengthInBeats(), 4.0, 1e-12);
    CHECK_NEAR ((Grid { 64, GridFeel::Straight }).lengthInBeats(), 0.0625, 1e-12);
    CHECK_NEAR ((Grid { 8, GridFeel::Triplet }).lengthInBeats(), 1.0 / 3.0, 1e-12);
    CHECK_NEAR ((Grid { 4, GridFeel::Dotted }).lengthInBeats(), 1.5, 1e-12);
    CHECK_NEAR ((Grid { 0, GridFeel::Straight }).lengthInBeats(), 0.0, 1e-12);
    CHECK_EQ_STR (gridName ({ 16, GridFeel::Straight }), "1/16");
    CHECK_EQ_STR (gridName ({ 8, GridFeel::Triplet }), "1/8T");
    CHECK_EQ_STR (gridName ({ 4, GridFeel::Dotted }), "1/4.");
    CHECK_EQ_STR (gridName ({ 0, GridFeel::Straight }), "Bar");
    CHECK (gridChoices().size() == 1 + 3 * 7);
}

VM_TEST ("snapping to the grid")
{
    TempoMap m;
    const Grid sixteenth { 16, GridFeel::Straight };
    CHECK_NEAR (snapBeatToGrid (m, 1.13, sixteenth), 1.25, 1e-12);
    CHECK_NEAR (snapBeatToGrid (m, 1.12, sixteenth), 1.0, 1e-12);
    CHECK_NEAR (snapBeatToGrid (m, -0.1, sixteenth), 0.0, 1e-12);
    CHECK_NEAR (snapBeatToGrid (m, -0.2, sixteenth), -0.25, 1e-12);
    CHECK_NEAR (snapBeatToGrid (m, 0.3, { 8, GridFeel::Triplet }), 1.0 / 3.0, 1e-12);
    CHECK_NEAR (snapBeatToGrid (m, 3.9, { 8, GridFeel::Triplet }), 4.0, 1e-12);

    // dotted quarters in 4/4: lines at 0, 1.5, 3 and then the bar line at 4
    const Grid dotted { 4, GridFeel::Dotted };
    CHECK_NEAR (snapBeatToGrid (m, 3.4, dotted), 3.0, 1e-12);
    CHECK_NEAR (snapBeatToGrid (m, 3.8, dotted), 4.0, 1e-12);
    CHECK_NEAR (snapBeatToGrid (m, 5.0, dotted), 5.5, 1e-12); // restarts at the bar line
    CHECK_NEAR (snapBeatToGrid (m, 2.0, dotted), 1.5, 1e-12);

    // bars
    const Grid bars { 0, GridFeel::Straight };
    CHECK_NEAR (snapBeatToGrid (m, 5.9, bars), 4.0, 1e-12);
    CHECK_NEAR (snapBeatToGrid (m, 6.1, bars), 8.0, 1e-12);

    // 7/8: quarter-note lines at 0, 1, 2, 3 and the bar line at 3.5
    TempoMap odd;
    odd.signatures = { { 0, 7, 8 } };
    const Grid quarter { 4, GridFeel::Straight };
    CHECK_NEAR (snapBeatToGrid (odd, 3.2, quarter), 3.0, 1e-12);
    CHECK_NEAR (snapBeatToGrid (odd, 3.3, quarter), 3.5, 1e-12);
    CHECK_NEAR (snapBeatToGrid (odd, 3.9, quarter), 3.5, 1e-12);
    CHECK_NEAR (snapBeatToGrid (odd, 4.6, quarter), 4.5, 1e-12);

    // in seconds, across a tempo change
    TempoMap t;
    t.tempos = { { 0.0, 120.0 }, { 4.0, 60.0 } };
    CHECK_NEAR (snapTimeToGrid (t, 0.26, quarter), 0.5, 1e-12);
    CHECK_NEAR (snapTimeToGrid (t, 2.6, quarter), 3.0, 1e-12);  // beat 4.6 -> 5 -> 2 s + 1 s
    CHECK_NEAR (snapTimeToGrid (t, 2.4, quarter), 2.0, 1e-12);

    // snapping is idempotent and never moves further than half a step (straight grids)
    for (double beat = -3.0; beat < 20.0; beat += 0.0731)
        for (int division : { 1, 2, 4, 8, 16, 32, 64 })
        {
            const Grid g { division, GridFeel::Straight };
            const double snapped = snapBeatToGrid (m, beat, g);
            CHECK (std::abs (snapped - beat) <= g.lengthInBeats() / 2.0 + 1e-9);
            CHECK_NEAR (snapBeatToGrid (m, snapped, g), snapped, 1e-9);
        }
}

VM_TEST ("next and previous grid line, grid lines for drawing")
{
    TempoMap m; // 120 bpm, 4/4
    const Grid quarter { 4, GridFeel::Straight };
    CHECK_NEAR (nextGridTime (m, 0.5, quarter, 1), 1.0, 1e-9);
    CHECK_NEAR (nextGridTime (m, 0.5, quarter, -1), 0.0, 1e-9);
    CHECK_NEAR (nextGridTime (m, 0.6, quarter, -1), 0.5, 1e-9);
    CHECK_NEAR (nextGridTime (m, 0.6, quarter, 1), 1.0, 1e-9);
    CHECK_NEAR (nextGridTime (m, 0.0, quarter, -1), -0.5, 1e-9);
    CHECK_NEAR (nextGridTime (m, 1.9, quarter, 1), 2.0, 1e-9);
    const Grid dotted { 4, GridFeel::Dotted };
    CHECK_NEAR (nextGridTime (m, 1.6, dotted, 1), 2.0, 1e-9);  // beat 3.2 -> bar line at 4
    CHECK_NEAR (nextGridTime (m, 2.0, dotted, -1), 1.5, 1e-9); // bar line -> last line of the previous bar (beat 3)
    CHECK_NEAR (nextGridTime (m, 1.0, { 0, GridFeel::Straight }, 1), 2.0, 1e-9);
    CHECK_NEAR (nextGridTime (m, 2.0, { 0, GridFeel::Straight }, -1), 0.0, 1e-9);

    const auto lines = gridLines (m, { 8, GridFeel::Straight }, 0.0, 2.0);
    CHECK (lines.size() == 9);
    if (lines.size() == 9)
    {
        CHECK (lines[0].isBar && lines[0].isBeat && lines[0].bar == 0);
        CHECK (! lines[1].isBar && ! lines[1].isBeat);
        CHECK (! lines[2].isBar && lines[2].isBeat);
        CHECK (lines[8].isBar && lines[8].bar == 1);
        CHECK_NEAR (lines[3].seconds, 0.75, 1e-12);
        CHECK_NEAR (lines[3].beat, 1.5, 1e-12);
    }
    CHECK (gridLines (m, { 0, GridFeel::Straight }, 0.0, 10.0).size() == 6);
    CHECK (gridLines (m, { 64, GridFeel::Straight }, 0.0, 1.0e6, 500).size() == 500);
    CHECK (gridLines (m, quarter, 5.0, 1.0).empty());
}

VM_TEST ("tempo: constant tempo with notes kept in seconds or in musical position")
{
    Fixture f;
    f.note (f.a).timeHandles.push_back ({ 0.5, 0.25 });
    f.doc.chords.push_back (*parseChord ("C"));
    f.doc.chords[0].startBeat = 4.0;
    f.doc.chords[0].endBeat = 8.0; // 2 s .. 4 s at 120 bpm
    const Document before = f.doc;

    // keep seconds: notes untouched, chords stay at their seconds
    auto r = setConstantTempo (f.doc, 60.0, NoteTiming::KeepSeconds);
    CHECK (r.changed && r.dirty.empty());
    CHECK_NEAR (f.doc.tempo.tempos[0].bpm, 60.0, 1e-12);
    for (std::size_t i = 0; i < before.tracks[0].notes.size(); ++i) CHECK (notesEqual (before.tracks[0].notes[i], f.track().notes[i]));
    CHECK_NEAR (f.doc.chords[0].startBeat, 2.0, 1e-12);
    CHECK_NEAR (f.doc.chords[0].endBeat, 4.0, 1e-12);
    CHECK_VALID (f.doc);
    CHECK (! setConstantTempo (f.doc, 60.0, NoteTiming::KeepSeconds).changed);

    // keep musical position: half tempo doubles every time, the source slices stay
    f.doc = before;
    r = setConstantTempo (f.doc, 60.0, NoteTiming::KeepMusicalPosition);
    CHECK (r.changed);
    CHECK (r.dirtyFor (f.trackId) != nullptr);
    CHECK_NEAR (r.dirtyFor (f.trackId)->start, 0.0, 1e-12);
    CHECK_NEAR (r.dirtyFor (f.trackId)->end, 10.0, 1e-12);
    CHECK_NEAR (f.note (f.b).start, 2.0, 1e-12);
    CHECK_NEAR (f.note (f.b).end, 4.0, 1e-12);
    CHECK_NEAR (f.note (f.b).srcStart, 1.0, 1e-12);
    CHECK_NEAR (f.note (f.a).end, f.note (f.b).start, 0.0); // still joined exactly
    CHECK_NEAR (f.note (f.a).timeHandles[0].dstTime, 0.5, 1e-12);
    CHECK_NEAR (f.note (f.a).timeHandles[0].srcTime, 0.5, 1e-12);
    CHECK_NEAR (f.note (f.d).end, 10.0, 1e-12);
    CHECK_NEAR (f.doc.chords[0].startBeat, 4.0, 1e-12); // chords keep their beats
    CHECK_VALID (f.doc);

    CHECK_NEAR (f.doc.tempo.tempos[0].bpm, 60.0, 1e-12);
    setConstantTempo (f.doc, 5000.0, NoteTiming::KeepSeconds);
    CHECK_NEAR (f.doc.tempo.tempos[0].bpm, kMaxBpm, 1e-12);
    CHECK (! setConstantTempo (f.doc, std::nan (""), NoteTiming::KeepSeconds).changed);
}

VM_TEST ("tempo: insert, move, change and remove tempo changes")
{
    Fixture f;
    auto r = insertTempoChange (f.doc, 8.0, 60.0, NoteTiming::KeepMusicalPosition);
    CHECK (r.changed && r.index == 1);
    // beat 8 = 4 s. D was [4,5) s = beats 8..10, now 2 s long
    CHECK_NEAR (f.note (f.d).start, 4.0, 1e-12);
    CHECK_NEAR (f.note (f.d).end, 6.0, 1e-12);
    CHECK_NEAR (f.note (f.a).end, 1.0, 1e-12);
    CHECK_NEAR (r.dirtyFor (f.trackId)->start, 4.0, 1e-12);
    CHECK_VALID (f.doc);

    CHECK (! insertTempoChange (f.doc, 8.0, 60.0, NoteTiming::KeepSeconds).changed);
    r = insertTempoChange (f.doc, 4.0, 90.0, NoteTiming::KeepSeconds);
    CHECK (r.changed && r.index == 1);
    CHECK (f.doc.tempo.tempos.size() == 3);
    CHECK_NEAR (f.doc.tempo.tempos[2].beat, 8.0, 1e-12);
    r = insertTempoChange (f.doc, 4.0, 100.0, NoteTiming::KeepSeconds); // replaces the one at beat 4
    CHECK (r.changed && r.index == 1 && f.doc.tempo.tempos.size() == 3);
    CHECK_NEAR (f.doc.tempo.tempos[1].bpm, 100.0, 1e-12);
    r = insertTempoChange (f.doc, 0.0, 110.0, NoteTiming::KeepSeconds); // replaces the first
    CHECK (r.changed && r.index == 0 && f.doc.tempo.tempos.size() == 3);
    CHECK (! insertTempoChange (f.doc, -1.0, 100.0, NoteTiming::KeepSeconds).changed);

    CHECK (tempoIndexAtBeat (f.doc.tempo, 3.9) == 0);
    CHECK (tempoIndexAtBeat (f.doc.tempo, 4.0) == 1);
    CHECK (tempoIndexAtBeat (f.doc.tempo, 100.0) == 2);

    CHECK (moveTempoChange (f.doc, 1, 6.0, NoteTiming::KeepSeconds).changed);
    CHECK_NEAR (f.doc.tempo.tempos[1].beat, 6.0, 1e-12);
    CHECK (moveTempoChange (f.doc, 1, 100.0, NoteTiming::KeepSeconds).changed); // clamped below the next one
    CHECK (f.doc.tempo.tempos[1].beat < 8.0 && f.doc.tempo.tempos[1].beat > 7.9);
    CHECK (! moveTempoChange (f.doc, 0, 3.0, NoteTiming::KeepSeconds).changed);
    CHECK (moveTempoChange (f.doc, 0, 3.0, NoteTiming::KeepSeconds).failure != nullptr);
    CHECK (! moveTempoChange (f.doc, 7, 3.0, NoteTiming::KeepSeconds).changed);

    CHECK (setTempoChangeBpm (f.doc, 1, 5.0, NoteTiming::KeepSeconds).changed);
    CHECK_NEAR (f.doc.tempo.tempos[1].bpm, kMinBpm, 1e-12);
    CHECK (! setTempoChangeBpm (f.doc, 9, 100.0, NoteTiming::KeepSeconds).changed);

    CHECK (! removeTempoChange (f.doc, 0, NoteTiming::KeepSeconds).changed);
    CHECK (removeTempoChange (f.doc, 1, NoteTiming::KeepSeconds).changed);
    CHECK (f.doc.tempo.tempos.size() == 2);
    CHECK_VALID (f.doc);

    // going back to the original tempo in musical mode restores the original note times
    Fixture g;
    const auto original = g.track().notes;
    insertTempoChange (g.doc, 2.0, 77.0, NoteTiming::KeepMusicalPosition);
    insertTempoChange (g.doc, 5.0, 143.0, NoteTiming::KeepMusicalPosition);
    CHECK (std::abs (g.note (g.d).start - 4.0) > 0.1);
    CHECK_VALID (g.doc);
    setConstantTempo (g.doc, 120.0, NoteTiming::KeepMusicalPosition);
    for (std::size_t i = 0; i < original.size(); ++i)
    {
        CHECK_NEAR (g.track().notes[i].start, original[i].start, 1e-9);
        CHECK_NEAR (g.track().notes[i].end, original[i].end, 1e-9);
    }

    TempoMap messy;
    messy.tempos = { { 4.0, 100.0 }, { 2.0, 5000.0 }, { -3.0, 80.0 } };
    messy.signatures = { { 3, 5, 4 }, { 2, 4, 3 } };
    CHECK (replaceTempoMap (g.doc, messy, NoteTiming::KeepSeconds).changed);
    CHECK_VALID (g.doc);
    CHECK_NEAR (g.doc.tempo.tempos.front().beat, 0.0, 1e-12);
    CHECK (g.doc.tempo.signatures.size() == 2 && g.doc.tempo.signatures[1].numerator == 5);
}

VM_TEST ("tempo: time signatures")
{
    Fixture f;
    const auto notes = f.track().notes;
    auto r = setTimeSignature (f.doc, 2, 3, 4);
    CHECK (r.changed && r.dirty.empty());
    CHECK (f.doc.tempo.signatures.size() == 2);
    CHECK (! setTimeSignature (f.doc, 2, 3, 4).changed);
    CHECK (setTimeSignature (f.doc, 2, 6, 8).changed);
    CHECK (f.doc.tempo.signatures.size() == 2 && f.doc.tempo.signatures[1].denominator == 8);
    CHECK (setTimeSignature (f.doc, 0, 3, 4).changed);
    CHECK (f.doc.tempo.signatures.size() == 2 && f.doc.tempo.signatures[0].numerator == 3);
    CHECK (! setTimeSignature (f.doc, 1, 4, 3).changed);
    CHECK (! setTimeSignature (f.doc, 1, 0, 4).changed);
    CHECK (! setTimeSignature (f.doc, -1, 4, 4).changed);
    CHECK (setTimeSignature (f.doc, 1, 4, 3).failure != nullptr);
    CHECK (! removeTimeSignature (f.doc, 0).changed);
    CHECK (! removeTimeSignature (f.doc, 5).changed);
    CHECK (removeTimeSignature (f.doc, 2).changed);
    CHECK (f.doc.tempo.signatures.size() == 1);
    for (std::size_t i = 0; i < notes.size(); ++i) CHECK (notesEqual (notes[i], f.track().notes[i]));
    CHECK_VALID (f.doc);
}
