#include "EditTestHelpers.h"

using namespace edittest;

VM_TEST ("key, scale and tuning operations")
{
    Document doc;
    CHECK (setKey (doc, 2, "Minor").changed);
    CHECK_EQ_STR (keyName (doc.scale), "D Minor");
    CHECK (! setKey (doc, 2, "Minor").changed);
    CHECK (! setKey (doc, 2, "Nonsense").changed);
    CHECK (setKey (doc, 2, "Nonsense").failure != nullptr);
    CHECK (transposeKey (doc, -3).changed);
    CHECK (doc.scale.tonic == 11);
    CHECK (! transposeKey (doc, 12).changed);

    CHECK (setScaleDegree (doc, 2, 350.0f).changed); // neutral third
    CHECK_NEAR (doc.scale.degreeCents[2], 350.0, 1e-6);
    CHECK_EQ_STR (doc.scale.name, "Custom");
    setScaleDegree (doc, 2, 900.0f); // clamped below the next degree (500)
    CHECK_NEAR (doc.scale.degreeCents[2], 499.0, 1e-6);
    CHECK (! setScaleDegree (doc, 0, 50.0f).changed);
    CHECK (! setScaleDegree (doc, 99, 50.0f).changed);
    auto r = addScaleDegree (doc, 600.0f);
    CHECK (r.changed && r.index == 4 && doc.scale.degreeCents.size() == 8);
    CHECK (! addScaleDegree (doc, 600.4f).changed);
    CHECK (! addScaleDegree (doc, 1300.0f).changed);
    CHECK (removeScaleDegree (doc, 4).changed);
    CHECK (doc.scale.degreeCents.size() == 7);
    CHECK (! removeScaleDegree (doc, 0).changed);
    CHECK_VALID (doc);

    CHECK (setTuningPreset (doc, "Just Intonation", 2).changed);
    CHECK_EQ_STR (doc.tuning.name, "Just Intonation");
    CHECK (! setTuningPreset (doc, "Just Intonation", 2).changed);
    CHECK (! setTuningPreset (doc, "nope").changed);
    CHECK (setReferencePitch (doc, 432.0).changed);
    CHECK_NEAR (doc.tuning.referenceHz, 432.0, 1e-12);
    CHECK_EQ_STR (doc.tuning.name, "Just Intonation");
    setTuningPreset (doc, "Vallotti"); // keeps the reference
    CHECK_NEAR (doc.tuning.referenceHz, 432.0, 1e-12);
    setReferencePitch (doc, 5.0);
    CHECK_NEAR (doc.tuning.referenceHz, 220.0, 1e-12);
    CHECK (! setReferencePitch (doc, std::nan ("")).changed);
    CHECK (setTuning (doc, Tuning {}).changed);
    CHECK_VALID (doc);
}

VM_TEST ("chord track: set, overwrite, replace, split, merge")
{
    Document doc;
    auto r = setChord (doc, 0.0, 4.0, "C");
    CHECK (r.changed && r.index == 0 && r.dirty.empty());
    setChord (doc, 4.0, 8.0, "g-7");
    setChord (doc, 8.0, 12.0, "F/A");
    CHECK (doc.chords.size() == 3);
    CHECK_EQ_STR (formatChord (doc.chords[1]), "Gm7");
    CHECK (! setChord (doc, 0.0, 4.0, "not a chord").changed);
    CHECK (! setChord (doc, 4.0, 4.0, "C").changed);
    CHECK_VALID (doc);

    // overwrite across two chords: both are cut back
    r = setChord (doc, 2.0, 6.0, "Am");
    CHECK (r.index == 1 && doc.chords.size() == 4);
    CHECK_NEAR (doc.chords[0].endBeat, 2.0, 1e-12);
    CHECK_NEAR (doc.chords[2].startBeat, 6.0, 1e-12);
    // inside one chord: it is cut in two
    r = setChord (doc, 9.0, 10.0, "Bb");
    CHECK (r.index == 4 && doc.chords.size() == 6);
    CHECK_EQ_STR (formatChord (doc.chords[3]), "F/A");
    CHECK_EQ_STR (formatChord (doc.chords[5]), "F/A");
    CHECK_NEAR (doc.chords[5].startBeat, 10.0, 1e-12);
    // covering everything
    setChord (doc, -1.0, 20.0, "E7");
    CHECK (doc.chords.size() == 1);
    CHECK_VALID (doc);

    CHECK (replaceChord (doc, 0, "E\xC3\xB8").changed);
    CHECK_EQ_STR (doc.chords[0].quality, "m7b5");
    CHECK_NEAR (doc.chords[0].endBeat, 20.0, 1e-12);
    CHECK (! replaceChord (doc, 0, "Em7b5").changed);
    CHECK (! replaceChord (doc, 0, "xx").changed);
    CHECK (replaceChord (doc, 0, "xx").failure != nullptr);
    CHECK (! replaceChord (doc, 3, "C").changed);

    r = splitChord (doc, 0, 4.0);
    CHECK (r.changed && r.index == 1 && doc.chords.size() == 2);
    CHECK_NEAR (doc.chords[0].endBeat, 4.0, 1e-12);
    CHECK_EQ_STR (doc.chords[1].quality, "m7b5");
    CHECK (! splitChord (doc, 0, 4.0).changed);
    CHECK (! splitChord (doc, 0, -1.0).changed);
    splitChord (doc, 1, 10.0);
    replaceChord (doc, 1, "A7");
    r = mergeChords (doc, 2, 0);
    CHECK (r.changed && doc.chords.size() == 1);
    CHECK_EQ_STR (doc.chords[0].quality, "m7b5");
    CHECK_NEAR (doc.chords[0].startBeat, -1.0, 1e-12);
    CHECK_NEAR (doc.chords[0].endBeat, 20.0, 1e-12);
    CHECK (! mergeChords (doc, 0, 0).changed);
    CHECK (! mergeChords (doc, 0, 4).changed);
    CHECK_VALID (doc);
}

VM_TEST ("chord track: boundaries, remove, transpose")
{
    Document doc;
    setChord (doc, 0.0, 4.0, "C");
    setChord (doc, 4.0, 8.0, "F");
    setChord (doc, 10.0, 12.0, "G/B");

    CHECK (moveChordEnd (doc, 0, 3.0).changed); // touching neighbour follows
    CHECK_NEAR (doc.chords[0].endBeat, 3.0, 1e-12);
    CHECK_NEAR (doc.chords[1].startBeat, 3.0, 1e-12);
    moveChordEnd (doc, 0, 100.0);
    CHECK_NEAR (doc.chords[0].endBeat, 8.0 - kMinChordBeats, 1e-12);
    CHECK_NEAR (doc.chords[1].startBeat, 8.0 - kMinChordBeats, 1e-12);
    moveChordStart (doc, 1, 4.0);
    CHECK_NEAR (doc.chords[0].endBeat, 4.0, 1e-12);
    moveChordEnd (doc, 1, 11.0); // not touching the third chord: stops at its start
    CHECK_NEAR (doc.chords[1].endBeat, 10.0, 1e-12);
    CHECK_NEAR (doc.chords[2].startBeat, 10.0, 1e-12);
    moveChordEnd (doc, 1, 9.0); // they touch now, so the third follows
    CHECK_NEAR (doc.chords[2].startBeat, 9.0, 1e-12);
    moveChordStart (doc, 0, -2.0);
    CHECK_NEAR (doc.chords[0].startBeat, -2.0, 1e-12);
    moveChordStart (doc, 0, 50.0);
    CHECK_NEAR (doc.chords[0].startBeat, 4.0 - kMinChordBeats, 1e-12);
    moveChordEnd (doc, 2, 30.0);
    CHECK_NEAR (doc.chords[2].endBeat, 30.0, 1e-12);
    CHECK (! moveChordEnd (doc, 2, 30.0).changed);
    CHECK (! moveChordEnd (doc, 7, 30.0).changed);
    CHECK_VALID (doc);

    CHECK (transposeChords (doc, 2).changed);
    CHECK_EQ_STR (formatChord (doc.chords[0]), "D");
    CHECK_EQ_STR (formatChord (doc.chords[2]), "A/Db");
    CHECK (! transposeChords (doc, 12).changed);
    transposeChords (doc, -2, 0.0, 4.0); // only the first chord overlaps
    CHECK_EQ_STR (formatChord (doc.chords[0]), "C");
    CHECK_EQ_STR (formatChord (doc.chords[1]), "G");
    setKey (doc, 0, "Major");
    CHECK (transposeKeyAndChords (doc, 5).changed);
    CHECK (doc.scale.tonic == 5);
    CHECK_EQ_STR (formatChord (doc.chords[0], &doc.scale), "F");

    CHECK (removeChord (doc, 1).changed);
    CHECK (doc.chords.size() == 2);
    CHECK (! removeChord (doc, 2).changed);
    CHECK (clearChords (doc).changed);
    CHECK (! clearChords (doc).changed);

    std::vector<ChordEvent> detected;
    for (const char* s : { "Am", "F", "C", "G" })
    {
        detected.push_back (*parseChord (s));
        detected.back().startBeat = 12.0 - 4.0 * double (detected.size());
        detected.back().endBeat = detected.back().startBeat + 5.0; // overlapping and unsorted on purpose
    }
    detected.push_back (ChordEvent {}); // zero length: dropped
    CHECK (replaceChords (doc, detected).changed);
    CHECK (doc.chords.size() == 4);
    CHECK_EQ_STR (formatChord (doc.chords[0]), "G");
    CHECK_VALID (doc);
    CHECK (! replaceChords (doc, doc.chords).changed);
}

VM_TEST ("track operations")
{
    Document doc;
    const TrackId a = addTrack (doc, "Lead");
    const TrackId b = addTrack (doc);
    const TrackId c = addTrack (doc, "Front", 0);
    CHECK (doc.tracks.size() == 3 && a != b && b != c);
    CHECK (trackIndex (doc, c) == 0 && trackIndex (doc, a) == 1 && trackIndex (doc, 999) == -1);
    CHECK_EQ_STR (doc.findTrack (b)->name, "Track 2");
    doc.findTrack (a)->notes.push_back (makeNote (doc, 1.0, 2.0));

    auto r = moveTrack (doc, c, 2);
    CHECK (r.changed && r.index == 2 && trackIndex (doc, c) == 2 && trackIndex (doc, a) == 0);
    CHECK (! moveTrack (doc, c, 99).changed);
    CHECK (moveTrack (doc, c, -5).changed && trackIndex (doc, c) == 0);
    CHECK (! moveTrack (doc, 999, 0).changed);

    CHECK (renameTrack (doc, a, "Vox").changed && ! renameTrack (doc, a, "Vox").changed);
    CHECK (setTrackColour (doc, a, 0xff112233u).changed && doc.findTrack (a)->colour == 0xff112233u);
    CHECK (setTrackGain (doc, a, -200.0f).changed);
    CHECK_NEAR (doc.findTrack (a)->gainDb, kMinTrackGainDb, 1e-6);
    CHECK (setTrackGain (doc, a, -3.0f).dirty.empty());
    CHECK (setTrackPan (doc, a, 3.0f).changed);
    CHECK_NEAR (doc.findTrack (a)->pan, 1.0, 1e-6);
    CHECK (! setTrackPan (doc, a, 1.0f).changed);
    CHECK (! setTrackPan (doc, 999, 0.0f).changed && setTrackPan (doc, 999, 0.0f).failure != nullptr);
    CHECK (setTrackShownAsReference (doc, b, true).changed);

    CHECK (isTrackAudible (doc, a) && isTrackAudible (doc, b));
    setTrackMute (doc, a, true);
    CHECK (! isTrackAudible (doc, a));
    setTrackMute (doc, a, false);
    setTrackSolo (doc, b, true);
    CHECK (! isTrackAudible (doc, a) && isTrackAudible (doc, b));
    setTrackSolo (doc, a, true);
    CHECK (isTrackAudible (doc, a) && isTrackAudible (doc, b) && ! isTrackAudible (doc, c));
    CHECK (setTrackSolo (doc, c, true, true).changed);
    CHECK (! doc.findTrack (a)->solo && ! doc.findTrack (b)->solo && isTrackAudible (doc, c));
    CHECK (! isTrackAudible (doc, 999));

    r = setTrackOffset (doc, a, 2.5);
    CHECK (r.changed);
    CHECK_NEAR (doc.findTrack (a)->notes[0].start, 3.5, 1e-12);
    CHECK_NEAR (r.dirtyFor (a)->start, 1.0, 1e-12);
    CHECK_NEAR (r.dirtyFor (a)->end, 4.5, 1e-12);
    CHECK (! doc.findTrack (a)->notes[0].isEdited (2.5));
    CHECK_VALID (doc);

    r = removeTrack (doc, a);
    CHECK (r.changed && r.removed.size() == 1 && doc.tracks.size() == 2 && doc.findTrack (a) == nullptr);
    CHECK (! removeTrack (doc, a).changed);
    const TrackId d = addTrack (doc, "New");
    CHECK (d != a); // ids are never reused
    CHECK_VALID (doc);
}

VM_TEST ("selection helpers")
{
    Fixture f;
    auto& t = f.track();
    t.notes.push_back (makeNote (f.doc, 6.0, 7.0, 72.2f));  // C5
    t.notes.push_back (makeNote (f.doc, 7.0, 8.0, 59.8f));  // rounds to C4, same as A
    const NoteId hi = t.notes[5].id, lo = t.notes[6].id;

    CHECK (allNotes (t).size() == 7 && allNotes (t).front() == f.a);
    CHECK (notesInTimeRange (t, 0.5, 2.4) == (NoteIds { f.a, f.b }));
    CHECK (notesInTimeRange (t, 2.4, 3.05) == (NoteIds { f.c, f.s }));
    CHECK (notesInTimeRange (t, 20.0, 30.0).empty());
    CHECK (notesInRect (t, 0.0, 5.0, 61.0, 65.0) == (NoteIds { f.b, f.c }));
    CHECK (notesInRect (t, 0.0, 5.0, 65.0, 61.0, true) == (NoteIds { f.b, f.c, f.s }));
    CHECK (notesWithSamePitch (t, { f.a }) == (NoteIds { f.a, lo }));
    CHECK (notesWithSamePitchClass (t, { f.a }) == (NoteIds { f.a, hi, lo }));
    CHECK (notesWithSamePitchClass (t, { f.a, f.b }) == (NoteIds { f.a, f.b, hi, lo }));
    CHECK (notesWithSamePitch (t, { f.s }).empty());
    movePitch (f.doc, t, { f.b }, -2.0); // edited pitch counts: 60.1
    CHECK (notesWithSamePitch (t, { f.a }) == (NoteIds { f.a, f.b, lo }));
    CHECK (notesOfKind (t, NoteKind::Sibilant) == NoteIds { f.s });
    CHECK (editedNotes (t) == NoteIds { f.b });
    CHECK (invertSelection (t, { f.a, f.b, f.c, f.s }) == (NoteIds { f.d, hi, lo }));
    CHECK (notesBetween (t, f.s, f.b) == (NoteIds { f.b, f.c, f.s }));
    CHECK (notesBetween (t, f.s, 9999).empty());
    CHECK (sortedByTime (t, { f.d, 9999, f.a, f.d }) == (NoteIds { f.a, f.d }));

    CHECK (nextNote (t, f.a) == f.b && nextNote (t, lo) == 0 && nextNote (t, 9999) == 0);
    CHECK (previousNote (t, f.b) == f.a && previousNote (t, f.a) == 0);
    CHECK (noteAtTime (t, 2.5) == f.c && noteAtTime (t, 2.95) == 0 && noteAtTime (t, 1.0) == f.b);
    CHECK (firstNoteFrom (t, 2.95) == f.s && firstNoteFrom (t, 99.0) == 0);

    double s = 0.0, e = 0.0;
    CHECK (selectionBounds (t, { f.c, f.d }, s, e));
    CHECK_NEAR (s, 2.4, 1e-12);
    CHECK_NEAR (e, 5.0, 1e-12);
    CHECK (! selectionBounds (t, { 9999 }, s, e));
}
