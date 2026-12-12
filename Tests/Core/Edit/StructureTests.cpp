#include "EditTestHelpers.h"

using namespace edittest;

VM_TEST ("split keeps the sound and creates a new id")
{
    Fixture f;
    setGain (f.track(), { f.d }, -3.0f);
    setFadeIn (f.track(), { f.d }, 0.1f);
    setFadeOut (f.track(), { f.d }, 0.2f);
    movePitch (f.doc, f.track(), { f.d }, 1.0);
    moveNoteEdge (f.track(), f.d, NoteEdge::End, 6.0); // [4,6) from src [4,5)
    addTimeHandle (f.track(), f.d, 4.5);
    moveTimeHandle (f.track(), f.d, 0, 4.8);
    addTimeHandle (f.track(), f.d, 5.5);
    const Note before = f.note (f.d);

    const auto r = splitNote (f.doc, f.trackId, f.d, 5.0);
    CHECK (r.changed && r.created.size() == 1);
    CHECK (f.track().notes.size() == 6);
    const Note& left = f.note (f.d);
    const Note& right = f.note (r.created[0]);
    CHECK (right.id != f.d);
    CHECK_NEAR (left.end, 5.0, 1e-12);
    CHECK_NEAR (right.start, 5.0, 1e-12);
    CHECK_NEAR (right.end, 6.0, 1e-12);
    CHECK_NEAR (left.srcEnd, right.srcStart, 1e-12);
    CHECK_NEAR (left.srcEnd, noteSrcTimeAt (before, 5.0), 1e-12);
    CHECK (left.timeHandles.size() == 1 && right.timeHandles.size() == 1);
    CHECK_NEAR (left.gainDb, -3.0, 1e-6);
    CHECK_NEAR (right.gainDb, -3.0, 1e-6);
    CHECK_NEAR (right.pitchShift, 1.0, 1e-6);
    CHECK_NEAR (left.fadeIn, 0.1, 1e-6);
    CHECK_NEAR (left.fadeOut, 0.0, 1e-6);
    CHECK_NEAR (right.fadeIn, 0.0, 1e-6);
    CHECK_NEAR (right.fadeOut, 0.2, 1e-6);
    for (double t = 4.0; t < 6.0; t += 0.013)
        CHECK_NEAR (noteSrcTimeAt (t < 5.0 ? left : right, t), noteSrcTimeAt (before, t), 1e-9);
    CHECK_NEAR (r.dirty[0].start, 4.0, 1e-12);
    CHECK_NEAR (r.dirty[0].end, 6.0, 1e-12);
    CHECK_VALID (f.doc);

    CHECK (! splitNote (f.doc, f.trackId, f.d, 4.001).changed);
    CHECK (splitNote (f.doc, f.trackId, f.d, 4.001).failure != nullptr);
    CHECK (! splitNote (f.doc, f.trackId, f.d, 9.0).changed);
    CHECK (! splitNote (f.doc, f.trackId, 9999, 4.5).changed);
    CHECK (! splitNote (f.doc, 9999, f.d, 4.5).changed);

    // merging the halves gives the original note back
    const auto m = mergeNotes (f.track(), { f.d, r.created[0] });
    CHECK (m.changed && m.removed.size() == 1 && m.removed[0] == r.created[0]);
    const Note& merged = f.note (f.d);
    CHECK_NEAR (merged.start, before.start, 1e-12);
    CHECK_NEAR (merged.end, before.end, 1e-12);
    CHECK_NEAR (merged.srcEnd, before.srcEnd, 1e-12);
    CHECK (merged.timeHandles.size() == 2); // the junction lies on a straight segment and is dropped
    CHECK_NEAR (merged.fadeOut, 0.2, 1e-6);
    for (double t = 4.0; t < 6.0; t += 0.013) CHECK_NEAR (noteSrcTimeAt (merged, t), noteSrcTimeAt (before, t), 1e-9);
    CHECK_VALID (f.doc);
}

VM_TEST ("merge joins runs of neighbours and keeps different stretches")
{
    Fixture f;
    CHECK (canMerge (f.track(), f.a, f.b));
    CHECK (! canMerge (f.track(), f.b, f.a));
    CHECK (! canMerge (f.track(), f.a, f.c));
    CHECK (! mergeNotes (f.track(), { f.a, f.c }).changed); // B is between them and not selected
    CHECK (! mergeNotes (f.track(), { f.a }).changed);

    // B is stretched to twice its length (C first moved out of the way); after merging the timing is kept
    deleteNotes (f.track(), { f.c });
    moveNoteEdge (f.track(), f.b, NoteEdge::End, 3.0);
    CHECK_NEAR (f.note (f.b).end, 3.0, 1e-12);
    const auto r = mergeNotes (f.track(), { f.a, f.b });
    CHECK (r.changed && r.removed == NoteIds { f.b });
    const Note& m = f.note (f.a);
    CHECK_NEAR (m.start, 0.0, 1e-12);
    CHECK_NEAR (m.end, 3.0, 1e-12);
    CHECK_NEAR (m.srcEnd, 2.0, 1e-12);
    CHECK (m.timeHandles.size() == 1);
    CHECK_NEAR (noteSrcTimeAt (m, 0.5), 0.5, 1e-12);
    CHECK_NEAR (noteSrcTimeAt (m, 2.0), 1.5, 1e-12);
    CHECK_VALID (f.doc);

    // three in a row merge into one; a gap in both source and timeline is kept as it is
    Fixture g;
    const auto r3 = mergeNotes (g.track(), { g.a, g.b, g.c, g.s });
    CHECK (r3.removed.size() == 3);
    CHECK (g.track().notes.size() == 2);
    const Note& all = g.note (g.a);
    CHECK_NEAR (all.end, 3.2, 1e-12);
    CHECK_NEAR (all.srcEnd, 3.2, 1e-12);
    for (double t = 0.0; t < 3.2; t += 0.05) CHECK_NEAR (noteSrcTimeAt (all, t), t, 1e-9);
    CHECK_VALID (g.doc);

    // touching on the timeline but with a hole in the source: not mergeable
    Fixture h;
    moveNotes (h.doc.tempo, h.track(), { h.c }, 0.1);
    CHECK (! canMerge (h.track(), h.c, h.s));
    CHECK (! mergeNotes (h.track(), { h.c, h.s }).changed);
}

VM_TEST ("moving a separation hands audio from one note to the other")
{
    Fixture f;
    auto r = moveSeparation (f.track(), f.a, 0.6);
    CHECK (r.changed);
    CHECK_NEAR (f.note (f.a).end, 0.6, 1e-12);
    CHECK_NEAR (f.note (f.a).srcEnd, 0.6, 1e-12);
    CHECK_NEAR (f.note (f.b).start, 0.6, 1e-12);
    CHECK_NEAR (f.note (f.b).srcStart, 0.6, 1e-12);
    CHECK (f.note (f.b).timeHandles.empty());
    CHECK (! f.note (f.a).isEdited() && ! f.note (f.b).isEdited()); // nothing moved in time
    moveSeparation (f.track(), f.a, 1.5);
    CHECK_NEAR (f.note (f.a).srcEnd, 1.5, 1e-12);
    CHECK_NEAR (f.note (f.b).srcStart, 1.5, 1e-12);
    moveSeparation (f.track(), f.a, 99.0);
    CHECK_NEAR (f.note (f.a).end, 2.0 - kMinNoteDuration, 1e-12);
    moveSeparation (f.track(), f.a, -99.0);
    CHECK_NEAR (f.note (f.a).end, kMinNoteDuration, 1e-12);
    CHECK_VALID (f.doc);
    CHECK (! moveSeparation (f.track(), f.c, 2.7).changed);                 // C and S are not joined
    CHECK (moveSeparation (f.track(), f.c, 2.7).failure != nullptr);
    CHECK (! moveSeparation (f.track(), f.d, 4.5).changed);                 // no right neighbour

    // with differently stretched notes the sound stays where it was
    Fixture g;
    deleteNotes (g.track(), { g.c });
    moveNoteEdge (g.track(), g.b, NoteEdge::End, 3.0); // B [1,3) from src [1,2)
    const Note a0 = g.note (g.a), b0 = g.note (g.b);
    const auto srcAt = [&] (double t) { return t < g.note (g.a).end ? noteSrcTimeAt (g.note (g.a), t) : noteSrcTimeAt (g.note (g.b), t); };
    const auto srcBefore = [&] (double t) { return t < a0.end ? noteSrcTimeAt (a0, t) : noteSrcTimeAt (b0, t); };
    moveSeparation (g.track(), g.a, 2.0);
    CHECK_NEAR (g.note (g.a).srcEnd, 1.5, 1e-12);
    CHECK (g.note (g.a).timeHandles.size() == 1);
    for (double t = 0.0; t < 3.0; t += 0.017) CHECK_NEAR (srcAt (t), srcBefore (t), 1e-9);
    CHECK_VALID (g.doc);
    moveSeparation (g.track(), g.a, 0.4);
    for (double t = 0.0; t < 3.0; t += 0.017) CHECK_NEAR (srcAt (t), srcBefore (t), 1e-9);
    CHECK_VALID (g.doc);
    moveSeparation (g.track(), g.a, 1.0); // back: exactly the original notes, without leftover handles
    CHECK_NEAR (g.note (g.a).srcEnd, 1.0, 1e-12);
    CHECK (g.note (g.a).timeHandles.empty() && g.note (g.b).timeHandles.empty());
    for (double t = 0.0; t < 3.0; t += 0.017) CHECK_NEAR (srcAt (t), srcBefore (t), 1e-9);
}

VM_TEST ("delete and clear range")
{
    Fixture f;
    auto r = deleteNotes (f.track(), { f.b, f.s, 9999 });
    CHECK (r.changed && r.removed.size() == 2);
    CHECK (f.track().notes.size() == 3);
    CHECK_NEAR (r.dirty[0].start, 1.0, 1e-12);
    CHECK_NEAR (r.dirty[0].end, 3.2, 1e-12);
    CHECK (! deleteNotes (f.track(), { f.b }).changed);
    CHECK_VALID (f.doc);

    Fixture g;
    r = clearRange (g.doc, g.trackId, 0.5, 1.5);
    CHECK (r.changed && r.created.empty() && r.removed.empty());
    CHECK_NEAR (g.note (g.a).end, 0.5, 1e-12);
    CHECK_NEAR (g.note (g.a).srcEnd, 0.5, 1e-12);
    CHECK_NEAR (g.note (g.b).start, 1.5, 1e-12);
    CHECK_NEAR (g.note (g.b).srcStart, 1.5, 1e-12);
    r = clearRange (g.doc, g.trackId, 4.2, 4.6); // inside D: cut in two
    CHECK (r.created.size() == 1);
    CHECK_NEAR (g.note (g.d).end, 4.2, 1e-12);
    CHECK_NEAR (g.note (r.created[0]).start, 4.6, 1e-12);
    CHECK_NEAR (g.note (r.created[0]).srcStart, 4.6, 1e-12);
    r = clearRange (g.doc, g.trackId, 2.0, 3.5); // C and S entirely
    CHECK (r.removed.size() == 2);
    CHECK (! clearRange (g.doc, g.trackId, 2.0, 3.5).changed);
    CHECK (! clearRange (g.doc, g.trackId, 3.0, 2.0).changed);
    CHECK (! clearRange (g.doc, 9999, 0.0, 9.0).changed);
    CHECK_VALID (g.doc);
}

VM_TEST ("copy, cut and paste")
{
    Fixture f;
    setGain (f.track(), { f.a }, -4.0f);
    const auto clip = copyNotes (f.track(), { f.b, f.a, 9999 });
    CHECK (clip.notes.size() == 2 && clip.notes[0].id == f.a);
    CHECK_NEAR (clip.start, 0.0, 1e-12);
    CHECK_NEAR (clip.duration(), 2.0, 1e-12);
    CHECK (copyNotes (f.track(), {}).empty());
    CHECK (canPaste (f.doc, f.trackId, clip));

    auto r = pasteNotes (f.doc, f.trackId, clip, 6.0);
    CHECK (r.changed && r.created.size() == 2 && r.removed.empty());
    CHECK (f.track().notes.size() == 7);
    const Note& p0 = f.note (r.created[0]);
    const Note& p1 = f.note (r.created[1]);
    CHECK (p0.id != f.a && p1.id != f.b && p0.id != p1.id);
    CHECK_NEAR (p0.start, 6.0, 1e-12);
    CHECK_NEAR (p1.end, 8.0, 1e-12);
    CHECK_NEAR (p0.srcStart, 0.0, 1e-12);
    CHECK_NEAR (p0.gainDb, -4.0, 1e-6);
    CHECK_NEAR (r.dirty[0].start, 6.0, 1e-12);
    CHECK_NEAR (r.dirty[0].end, 8.0, 1e-12);
    CHECK_VALID (f.doc);

    // pasting over existing notes replaces what is underneath
    r = pasteNotes (f.doc, f.trackId, clip, 4.5);
    CHECK_NEAR (f.note (f.d).end, 4.5, 1e-12);
    CHECK (r.created.size() == 2);
    CHECK (f.track().findNote (p0.id) == nullptr || f.note (r.created[1]).end <= 6.5 + 1e-12);
    CHECK_VALID (f.doc);

    Clipboard cut;
    r = cutNotes (f.track(), { f.a, f.b }, cut);
    CHECK (r.changed && cut.notes.size() == 2);
    CHECK (f.track().findNote (f.a) == nullptr);
    CHECK (! cutNotes (f.track(), { f.a }, cut).changed);
    CHECK (cut.notes.size() == 2); // a failed cut leaves the clipboard alone
    r = pasteNotes (f.doc, f.trackId, cut, 0.25);
    CHECK (r.changed);
    CHECK_VALID (f.doc);

    // other tracks: only one that shares the audio, or an empty one that then adopts it
    auto audio = std::make_shared<AudioData>();
    audio->channels.push_back (std::vector<float> (44100, 0.0f));
    f.track().audio = audio;
    const auto clip2 = copyNotes (f.track(), allNotes (f.track()));
    const TrackId empty = addTrack (f.doc, "Empty");
    const TrackId other = addTrack (f.doc, "Other");
    f.doc.findTrack (other)->audio = std::make_shared<AudioData>();
    CHECK (! canPaste (f.doc, other, clip2));
    r = pasteNotes (f.doc, other, clip2, 0.0);
    CHECK (! r.changed && r.failure != nullptr);
    CHECK (canPaste (f.doc, empty, clip2));
    r = pasteNotes (f.doc, empty, clip2, 1.0);
    CHECK (r.changed && f.doc.findTrack (empty)->audio == audio);
    CHECK (f.doc.findTrack (empty)->notes.size() == clip2.notes.size());
    CHECK (r.dirtyFor (empty) != nullptr);
    CHECK (! pasteNotes (f.doc, empty, Clipboard {}, 0.0).changed);
    CHECK_VALID (f.doc);
}

VM_TEST ("reset: each category separately and everything")
{
    Fixture f;
    auto& t = f.track();
    movePitch (f.doc, t, { f.d }, 1.5);
    setPitchModulation (t, { f.d }, 0.2f);
    setPitchDrift (t, { f.d }, 0.3f);
    setFormantShift (t, { f.d }, 2.0f);
    setGain (t, { f.d }, -5.0f);
    setFadeIn (t, { f.d }, 0.1f);
    setMuted (t, { f.d }, true);
    setAttackSpeed (t, { f.d }, 0.4f);
    moveNotes (f.doc.tempo, t, { f.d }, 0.6);
    moveNoteEdge (t, f.d, NoteEdge::End, 6.5);
    addTimeHandle (t, f.d, 5.0);
    moveTimeHandle (t, f.d, 0, 5.3);

    CHECK (resetEdits (t, { f.d }, Reset::PitchCenter).changed);
    CHECK (f.note (f.d).pitchShift == 0.0f && ! f.note (f.d).pitchEditedByHand);
    CHECK (f.note (f.d).pitchModulation == 0.2f);
    CHECK (! resetEdits (t, { f.d }, Reset::PitchCenter).changed);
    resetEdits (t, { f.d }, Reset::PitchModulation);
    CHECK (f.note (f.d).pitchModulation == 1.0f && f.note (f.d).pitchDrift == 0.3f);
    resetEdits (t, { f.d }, Reset::PitchDrift);
    CHECK (f.note (f.d).pitchDrift == 1.0f && f.note (f.d).formantShift == 2.0f);
    resetEdits (t, { f.d }, Reset::Formants);
    CHECK (f.note (f.d).formantShift == 0.0f && f.note (f.d).gainDb == -5.0f);
    resetEdits (t, { f.d }, Reset::Gain);
    CHECK (f.note (f.d).gainDb == 0.0f && f.note (f.d).fadeIn == 0.1f && f.note (f.d).muted);
    resetEdits (t, { f.d }, Reset::Fades | Reset::Mute);
    CHECK (f.note (f.d).fadeIn == 0.0f && ! f.note (f.d).muted && f.note (f.d).attackSpeed == 0.4f);
    resetEdits (t, { f.d }, Reset::AttackSpeed);
    CHECK (f.note (f.d).attackSpeed == 0.0f && f.note (f.d).timeHandles.size() == 1);
    resetEdits (t, { f.d }, Reset::TimeHandles);
    CHECK (f.note (f.d).timeHandles.empty());
    CHECK_NEAR (f.note (f.d).start, 4.6, 1e-12);
    CHECK (f.note (f.d).isEdited());
    const auto r = resetEdits (t, { f.d }, Reset::Timing);
    CHECK (r.changed);
    CHECK_NEAR (f.note (f.d).start, 4.0, 1e-12);
    CHECK_NEAR (f.note (f.d).end, 5.0, 1e-12);
    CHECK_NEAR (r.dirty[0].end, 6.5, 1e-12);
    CHECK (! f.note (f.d).isEdited());
    CHECK_VALID (f.doc);

    // everything at once, with a track offset
    Fixture g;
    setTrackOffset (g.doc, g.trackId, 10.0);
    CHECK_NEAR (g.note (g.d).start, 14.0, 1e-12);
    CHECK (! g.note (g.d).isEdited (10.0));
    movePitch (g.doc, g.track(), { g.d }, -2.0);
    setGain (g.track(), { g.d }, 3.0f);
    moveNotes (g.doc.tempo, g.track(), { g.d }, 2.0);
    CHECK (g.note (g.d).isEdited (10.0));
    CHECK (editedNotes (g.track()) == NoteIds { g.d });
    resetEdits (g.track(), allNotes (g.track()));
    CHECK (editedNotes (g.track()).empty());
    CHECK_NEAR (g.note (g.d).start, 14.0, 1e-12);
    CHECK_VALID (g.doc);
}

VM_TEST ("reset timing: an occupied original place keeps the note where it is")
{
    Fixture f;
    TimeMove freeMove;
    freeMove.stretchNeighbours = false;
    moveNotes (f.doc.tempo, f.track(), { f.c }, 0.9, freeMove); // C to [3.3,3.8)
    CHECK_NEAR (f.note (f.c).start, 3.3, 1e-12);
    moveNoteEdge (f.track(), f.b, NoteEdge::End, 2.7); // B now covers C's old place
    CHECK_NEAR (f.note (f.b).end, 2.7, 1e-12);

    CHECK (! resetEdits (f.track(), { f.c }, Reset::Timing).changed);
    CHECK_NEAR (f.note (f.c).start, 3.3, 1e-12);
    CHECK_VALID (f.doc);

    CHECK (resetEdits (f.track(), { f.b, f.c }, Reset::Timing).changed); // both together fit
    CHECK_NEAR (f.note (f.c).start, 2.4, 1e-12);
    CHECK_NEAR (f.note (f.b).end, 2.0, 1e-12);
    CHECK (f.track().notes[2].id == f.c);
    CHECK_VALID (f.doc);
}
