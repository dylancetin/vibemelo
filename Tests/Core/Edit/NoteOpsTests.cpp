#include "EditTestHelpers.h"

using namespace edittest;

VM_TEST ("pitch: fine movement shifts every note by the same amount")
{
    Fixture f;
    const auto r = movePitch (f.doc, f.track(), { f.a, f.b, f.s }, 0.5);
    CHECK (r.changed);
    CHECK_NEAR (f.note (f.a).pitch(), 60.8, 1e-5);
    CHECK_NEAR (f.note (f.b).pitch(), 62.6, 1e-5);
    CHECK (f.note (f.a).pitchEditedByHand && f.note (f.b).pitchEditedByHand);
    CHECK (f.note (f.s).pitchShift == 0.0f && ! f.note (f.s).pitchEditedByHand); // sibilants have no pitch to move
    CHECK (! f.note (f.c).pitchEditedByHand);
    CHECK (r.dirty.size() == 1 && r.dirty[0].track == f.trackId);
    CHECK_NEAR (r.dirty[0].start, 0.0, 1e-12);
    CHECK_NEAR (r.dirty[0].end, 2.0, 1e-12);
    CHECK_VALID (f.doc);

    CHECK (! movePitch (f.doc, f.track(), { f.a }, 0.0).changed);
    CHECK (! movePitch (f.doc, f.track(), { 9999 }, 1.0).changed);
    CHECK (! movePitch (f.doc, f.track(), {}, 1.0).changed);
    CHECK (! movePitch (f.doc, f.track(), { f.s }, 1.0).changed);
    CHECK (! movePitch (f.doc, f.track(), { f.a }, std::nan ("")).changed);

    movePitch (f.doc, f.track(), { f.a }, 1000.0);
    CHECK_NEAR (f.note (f.a).pitch(), kMaxPitch, 1e-4);
    movePitch (f.doc, f.track(), { f.a }, -1000.0);
    CHECK_NEAR (f.note (f.a).pitch(), kMinPitch, 1e-4);
}

VM_TEST ("pitch: coarse movement snaps the anchor, the group keeps its offsets")
{
    Fixture f;
    PitchMove o;
    o.snap = PitchSnap::Semitone;
    // anchor defaults to the first note (60.3): 61.7 snaps to 62 -> everything moves +1.7
    movePitch (f.doc, f.track(), { f.a, f.b }, 1.4, o);
    CHECK_NEAR (f.note (f.a).pitch(), 62.0, 1e-5);
    CHECK_NEAR (f.note (f.b).pitch(), 63.8, 1e-5);

    Fixture g;
    o.anchor = g.b; // 62.1 + 0 snaps to 62 -> everything moves -0.1
    movePitch (g.doc, g.track(), { g.a, g.b }, 0.0, o);
    CHECK_NEAR (g.note (g.b).pitch(), 62.0, 1e-5);
    CHECK_NEAR (g.note (g.a).pitch(), 60.2, 1e-5);

    Fixture h;
    o = {};
    o.snap = PitchSnap::Semitone;
    o.snapEachNote = true;
    movePitch (h.doc, h.track(), { h.a, h.b }, 1.3, o); // 61.6 -> 62, 63.4 -> 63
    CHECK_NEAR (h.note (h.a).pitch(), 62.0, 1e-5);
    CHECK_NEAR (h.note (h.b).pitch(), 63.0, 1e-5);

    Fixture k; // scale snap in C major: 60.3 + 1 = 61.3 -> D
    o = {};
    o.snap = PitchSnap::Scale;
    movePitch (k.doc, k.track(), { k.a }, 1.0, o);
    CHECK_NEAR (k.note (k.a).pitch(), 62.0, 1e-5);

    // non-equal tuning: the snapped note sits on the tuning's pitch
    Fixture j;
    j.doc.tuning = makeTuning ("Just Intonation", 0);
    o = {};
    o.snap = PitchSnap::Semitone;
    movePitch (j.doc, j.track(), { j.c }, 0.0, o);
    CHECK_NEAR (j.note (j.c).pitch(), 64.01955, 1e-4);
}

VM_TEST ("pitch: set, nudge, modulation, drift, formants")
{
    Fixture f;
    CHECK (setPitch (f.track(), { f.a, f.b, f.s }, 65.0).changed);
    CHECK_NEAR (f.note (f.a).pitch(), 65.0, 1e-5);
    CHECK_NEAR (f.note (f.b).pitch(), 65.0, 1e-5);
    CHECK (f.note (f.a).pitchEditedByHand);
    CHECK (! setPitch (f.track(), { f.a }, 65.0).changed);

    Fixture g;
    nudgePitch (g.doc, g.track(), { g.a }, 1, PitchSnap::Scale);
    CHECK_NEAR (g.note (g.a).pitch(), 62.0, 1e-5);
    nudgePitch (g.doc, g.track(), { g.b }, 1, PitchSnap::Off);
    CHECK_NEAR (g.note (g.b).pitch(), 63.1, 1e-5);
    nudgePitch (g.doc, g.track(), { g.b }, -2, PitchSnap::Semitone);
    CHECK_NEAR (g.note (g.b).pitch(), 62.0, 1e-5);
    CHECK (! nudgePitch (g.doc, g.track(), { g.b }, 0, PitchSnap::Semitone).changed);

    CHECK (setPitchModulation (g.track(), { g.a, g.s }, 0.5f).changed);
    CHECK_NEAR (g.note (g.a).pitchModulation, 0.5, 1e-6);
    CHECK_NEAR (g.note (g.s).pitchModulation, 1.0, 1e-6);
    adjustPitchModulation (g.track(), { g.a }, -1.0f);
    CHECK_NEAR (g.note (g.a).pitchModulation, -0.5, 1e-6);
    setPitchModulation (g.track(), { g.a }, 100.0f);
    CHECK_NEAR (g.note (g.a).pitchModulation, kMaxPitchScale, 1e-6);
    CHECK (! setPitchModulation (g.track(), { g.a }, std::nanf ("")).changed);

    setPitchDrift (g.track(), { g.a }, 0.0f);
    CHECK_NEAR (g.note (g.a).pitchDrift, 0.0, 1e-6);
    adjustPitchDrift (g.track(), { g.a }, 0.25f);
    CHECK_NEAR (g.note (g.a).pitchDrift, 0.25, 1e-6);
    adjustPitchDrift (g.track(), { g.a }, -100.0f);
    CHECK_NEAR (g.note (g.a).pitchDrift, kMinPitchScale, 1e-6);

    setFormantShift (g.track(), { g.a, g.s }, 3.0f);
    CHECK_NEAR (g.note (g.a).formantShift, 3.0, 1e-6);
    CHECK_NEAR (g.note (g.s).formantShift, 0.0, 1e-6);
    adjustFormantShift (g.track(), { g.a }, 100.0f);
    CHECK_NEAR (g.note (g.a).formantShift, kMaxFormantShift, 1e-6);
    CHECK_VALID (g.doc);
}

VM_TEST ("level: gain, fades, mute, attack speed, kind")
{
    Fixture f;
    CHECK (setGain (f.track(), { f.a, f.s }, -6.0f).changed);
    CHECK_NEAR (f.note (f.a).gainDb, -6.0, 1e-6);
    CHECK_NEAR (f.note (f.s).gainDb, -6.0, 1e-6);
    adjustGain (f.track(), { f.a }, 100.0f);
    CHECK_NEAR (f.note (f.a).gainDb, kMaxGainDb, 1e-6);
    adjustGain (f.track(), { f.a }, -500.0f);
    CHECK_NEAR (f.note (f.a).gainDb, kMinGainDb, 1e-6);
    CHECK (! setGain (f.track(), { f.s }, -6.0f).changed);

    setFadeIn (f.track(), { f.a }, 0.7f);
    setFadeOut (f.track(), { f.a }, 0.7f);
    CHECK_NEAR (f.note (f.a).fadeIn, 0.7, 1e-6);
    CHECK_NEAR (f.note (f.a).fadeOut, 0.3, 1e-6);
    setFadeIn (f.track(), { f.a }, -1.0f);
    CHECK_NEAR (f.note (f.a).fadeIn, 0.0, 1e-6);

    setMuted (f.track(), { f.a }, true);
    CHECK (toggleMuted (f.track(), { f.a, f.b }).changed); // one audible -> mute all
    CHECK (f.note (f.a).muted && f.note (f.b).muted);
    toggleMuted (f.track(), { f.a, f.b });
    CHECK (! f.note (f.a).muted && ! f.note (f.b).muted);

    setAttackSpeed (f.track(), { f.d }, 0.5f);
    adjustAttackSpeed (f.track(), { f.d }, 5.0f);
    CHECK_NEAR (f.note (f.d).attackSpeed, 1.0, 1e-6);
    setAttackSpeed (f.track(), { f.d }, -3.0f);
    CHECK_NEAR (f.note (f.d).attackSpeed, -1.0, 1e-6);

    CHECK (setNoteKind (f.track(), { f.s }, NoteKind::Pitched).changed);
    CHECK (f.note (f.s).kind == NoteKind::Pitched);
    CHECK (! setNoteKind (f.track(), { f.s }, NoteKind::Pitched).changed);
    setNoteKind (f.track(), { f.a }, NoteKind::Noise);
    CHECK (! setFormantShift (f.track(), { f.a }, 2.0f).changed);
    CHECK_VALID (f.doc);
}

VM_TEST ("time: moving notes stretches joined neighbours and stops at obstacles")
{
    Fixture f;
    TempoMap& tm = f.doc.tempo;
    // C is free on both sides
    auto r = moveNotes (tm, f.track(), { f.c }, 0.05);
    CHECK (r.changed);
    CHECK_NEAR (f.note (f.c).start, 2.45, 1e-12);
    CHECK_NEAR (f.note (f.c).end, 2.95, 1e-12);
    CHECK_NEAR (r.dirty[0].start, 2.4, 1e-12);
    CHECK_NEAR (r.dirty[0].end, 2.95, 1e-12);
    moveNotes (tm, f.track(), { f.c }, 1.0); // stops at the sibilant
    CHECK_NEAR (f.note (f.c).end, 3.0, 1e-12);
    CHECK (! moveNotes (tm, f.track(), { f.c }, 1.0).changed || f.note (f.c).end > 3.0); // now joined: squeezes S
    CHECK_VALID (f.doc);

    Fixture g;
    g.note (g.a).timeHandles.push_back ({ 0.5, 0.5 });
    moveNotes (g.doc.tempo, g.track(), { g.b }, 0.2); // A is joined: its end follows
    CHECK_NEAR (g.note (g.b).start, 1.2, 1e-12);
    CHECK_NEAR (g.note (g.b).end, 2.2, 1e-12);
    CHECK_NEAR (g.note (g.a).end, 1.2, 1e-12);
    CHECK_NEAR (g.note (g.a).start, 0.0, 1e-12);
    CHECK_NEAR (g.note (g.a).timeHandles[0].dstTime, 0.6, 1e-12); // handle keeps its relative place
    CHECK_NEAR (g.note (g.b).srcStart, 1.0, 1e-12);
    moveNotes (g.doc.tempo, g.track(), { g.b }, -0.7);
    CHECK_NEAR (g.note (g.b).start, 0.5, 1e-12);
    CHECK_NEAR (g.note (g.a).end, 0.5, 1e-12);
    moveNotes (g.doc.tempo, g.track(), { g.b }, -5.0); // A is squeezed to its minimum, 1/8 of its source length
    CHECK_NEAR (g.note (g.a).end, 0.125, 1e-12);
    CHECK_NEAR (g.note (g.b).start, 0.125, 1e-12);
    CHECK_VALID (g.doc);

    Fixture h; // moving both joined notes together: no stretching
    moveNotes (h.doc.tempo, h.track(), { h.a, h.b }, 0.3);
    CHECK_NEAR (h.note (h.a).start, 0.3, 1e-12);
    CHECK_NEAR (h.note (h.a).duration(), 1.0, 1e-12);
    CHECK_NEAR (h.note (h.b).end, 2.3, 1e-12);
    moveNotes (h.doc.tempo, h.track(), { h.a, h.b }, 5.0); // gap to C was 0.1
    CHECK_NEAR (h.note (h.b).end, 2.4, 1e-12);
    moveNotes (h.doc.tempo, h.track(), { h.a, h.b }, -50.0); // nothing on the left: free
    CHECK_NEAR (h.note (h.a).start, -49.6, 1e-9);
    CHECK_VALID (h.doc);

    // selecting the outer notes of A-B: B between them just shifts along
    Fixture k;
    auto& t = k.track();
    t.notes.insert (t.notes.begin() + 2, makeNote (k.doc, 2.0, 2.4, 63.0f)); // E joined between B and C
    const NoteId e = t.notes[2].id;
    moveNotes (k.doc.tempo, t, { k.b, k.c }, 0.08); // (C has 0.1 s of room before S)
    CHECK_NEAR (k.note (e).start, 2.08, 1e-12);
    CHECK_NEAR (k.note (e).end, 2.48, 1e-12);
    CHECK_NEAR (k.note (k.a).end, 1.08, 1e-12);
    CHECK_VALID (k.doc);
}

VM_TEST ("time: free move jumps into free space or stops at the obstacle")
{
    Fixture f;
    TimeMove o;
    o.stretchNeighbours = false;
    moveNotes (f.doc.tempo, f.track(), { f.c }, 1.2, o); // [3.6,4.1) would hit D: stop at S instead
    CHECK_NEAR (f.note (f.c).start, 2.5, 1e-12);
    moveNotes (f.doc.tempo, f.track(), { f.c }, 0.75, o); // [3.25,3.75) is free
    CHECK_NEAR (f.note (f.c).start, 3.25, 1e-12);
    CHECK (f.track().notes[3].id == f.c); // re-sorted behind S
    CHECK (f.track().notes[2].id == f.s);
    CHECK_VALID (f.doc);
    moveNotes (f.doc.tempo, f.track(), { f.b }, -0.5, o); // joined to A: cannot go left, A is not touched
    CHECK_NEAR (f.note (f.b).start, 1.0, 1e-12);
    CHECK_NEAR (f.note (f.a).end, 1.0, 1e-12);
    CHECK_VALID (f.doc);
}

VM_TEST ("time: moving with grid snap")
{
    Fixture f; // 120 bpm: quarter notes are 0.5 s apart
    TimeMove o;
    o.snap = TimeSnap::Absolute;
    o.grid = { 4, GridFeel::Straight };
    moveNotes (f.doc.tempo, f.track(), { f.c }, 0.33, o); // 2.73 -> 2.5
    CHECK_NEAR (f.note (f.c).start, 2.5, 1e-12);

    Fixture g;
    o.snap = TimeSnap::Relative;
    g.note (g.d).start = 4.1; // off the grid; relative snap keeps the offset
    moveNotes (g.doc.tempo, g.track(), { g.d }, 0.6, o); // 1.2 beats -> 1 step
    CHECK_NEAR (g.note (g.d).start, 4.6, 1e-12);
    CHECK_NEAR (g.note (g.d).end, 5.5, 1e-12);
    moveNotes (g.doc.tempo, g.track(), { g.d }, 0.2, o); // less than half a step
    CHECK_NEAR (g.note (g.d).start, 4.6, 1e-12);

    Fixture h; // anchor decides which note lands on the grid
    o.snap = TimeSnap::Absolute;
    o.anchor = h.d;
    h.note (h.c).start = 2.45;
    moveNotes (h.doc.tempo, h.track(), { h.c, h.d }, 0.04, o); // D 4.04 -> 4.0: delta 0
    CHECK_NEAR (h.note (h.c).start, 2.45, 1e-12);
    o.anchor = h.c; // C 2.49 -> 2.5: delta +0.05
    moveNotes (h.doc.tempo, h.track(), { h.c, h.d }, 0.04, o);
    CHECK_NEAR (h.note (h.c).start, 2.5, 1e-12);
    CHECK_NEAR (h.note (h.d).start, 4.05, 1e-12);
    CHECK_VALID (h.doc);
}

VM_TEST ("time: stretching by a note's start or end")
{
    Fixture f;
    f.note (f.d).timeHandles.push_back ({ 4.5, 4.5 });
    auto r = moveNoteEdge (f.track(), f.d, NoteEdge::End, 6.0);
    CHECK (r.changed);
    CHECK_NEAR (f.note (f.d).end, 6.0, 1e-12);
    CHECK_NEAR (f.note (f.d).srcEnd, 5.0, 1e-12);
    CHECK_NEAR (f.note (f.d).timeHandles[0].dstTime, 5.0, 1e-12);
    CHECK_NEAR (r.dirty[0].start, 4.0, 1e-12);
    CHECK_NEAR (r.dirty[0].end, 6.0, 1e-12);
    moveNoteEdge (f.track(), f.d, NoteEdge::End, 4.0001); // minimum is 1/8 of the source length
    CHECK_NEAR (f.note (f.d).end, 4.125, 1e-12);

    // the boundary between joined notes moves both
    moveNoteEdge (f.track(), f.a, NoteEdge::End, 1.3);
    CHECK_NEAR (f.note (f.a).end, 1.3, 1e-12);
    CHECK_NEAR (f.note (f.b).start, 1.3, 1e-12);
    CHECK_NEAR (f.note (f.b).end, 2.0, 1e-12);
    moveNoteEdge (f.track(), f.a, NoteEdge::End, 5.0);
    CHECK_NEAR (f.note (f.a).end, 1.875, 1e-12);
    CHECK_NEAR (f.note (f.b).start, 1.875, 1e-12);
    moveNoteEdge (f.track(), f.b, NoteEdge::Start, 0.5);
    CHECK_NEAR (f.note (f.a).end, 0.5, 1e-12);
    CHECK_NEAR (f.note (f.b).start, 0.5, 1e-12);
    CHECK_VALID (f.doc);

    Fixture g;
    CHECK (! moveNoteEdge (g.track(), g.a, NoteEdge::End, 1.3, false).changed); // not keeping joined: B is in the way
    moveNoteEdge (g.track(), g.a, NoteEdge::End, 0.6, false);                    // shortening leaves a gap
    CHECK_NEAR (g.note (g.a).end, 0.6, 1e-12);
    CHECK_NEAR (g.note (g.b).start, 1.0, 1e-12);
    moveNoteEdge (g.track(), g.c, NoteEdge::End, 3.5); // S is not joined (gap 0.1): stop there
    CHECK_NEAR (g.note (g.c).end, 3.0, 1e-12);
    moveNoteEdge (g.track(), g.c, NoteEdge::Start, 0.0); // stops at B's end
    CHECK_NEAR (g.note (g.c).start, 2.0, 1e-12);
    CHECK (! moveNoteEdge (g.track(), 9999, NoteEdge::Start, 0.0).changed);
    CHECK_VALID (g.doc);

    Fixture h; // a range: A..B stretched to the start of C, everything inside scales
    stretchNotes (h.track(), { h.a, h.b }, NoteEdge::End, 3.0);
    CHECK_NEAR (h.note (h.a).end, 1.2, 1e-12);
    CHECK_NEAR (h.note (h.b).start, 1.2, 1e-12);
    CHECK_NEAR (h.note (h.b).end, 2.4, 1e-12);
    stretchNotes (h.track(), { h.a, h.c }, NoteEdge::Start, 1.45); // A..C (B included) squeezed from the left
    CHECK_NEAR (h.note (h.c).end, 2.9, 1e-12);
    CHECK_NEAR (h.note (h.a).start, 1.45, 1e-12);
    CHECK_NEAR (h.note (h.a).end, 2.9 - (2.9 - 1.2) * 0.5, 1e-12);
    CHECK_NEAR (h.note (h.c).start, 2.9 - 0.25, 1e-12);
    CHECK_VALID (h.doc);
}

VM_TEST ("time handles: add, move, remove")
{
    Fixture f;
    auto r = addTimeHandle (f.track(), f.d, 4.5);
    CHECK (r.changed && r.index == 0 && r.dirty.empty());
    CHECK_NEAR (f.note (f.d).timeHandles[0].srcTime, 4.5, 1e-12);
    CHECK (! addTimeHandle (f.track(), f.d, 4.5002).changed);
    CHECK (addTimeHandle (f.track(), f.d, 4.5002).failure != nullptr);
    CHECK (! addTimeHandle (f.track(), f.d, 4.0).changed);
    CHECK (! addTimeHandle (f.track(), f.d, 7.0).changed);
    CHECK (! addTimeHandle (f.track(), 9999, 4.5).changed);
    r = addTimeHandle (f.track(), f.d, 4.2);
    CHECK (r.index == 0 && f.note (f.d).timeHandles.size() == 2);
    CHECK (timeHandleAt (f.note (f.d), 4.52, 0.05) == 1);
    CHECK (timeHandleAt (f.note (f.d), 4.7, 0.05) == -1);

    r = moveTimeHandle (f.track(), f.d, 1, 4.8);
    CHECK (r.changed && ! r.dirty.empty());
    CHECK_NEAR (noteSrcTimeAt (f.note (f.d), 4.5), 4.2 + 0.3 * 0.3 / 0.6, 1e-12);
    CHECK_NEAR (noteSrcTimeAt (f.note (f.d), 4.9), 4.75, 1e-12);
    moveTimeHandle (f.track(), f.d, 1, 99.0);
    CHECK_NEAR (f.note (f.d).timeHandles[1].dstTime, 5.0 - kMinHandleGap, 1e-12);
    moveTimeHandle (f.track(), f.d, 1, -99.0);
    CHECK_NEAR (f.note (f.d).timeHandles[1].dstTime, 4.2 + kMinHandleGap, 1e-12);
    CHECK (! moveTimeHandle (f.track(), f.d, 5, 4.5).changed);
    CHECK_VALID (f.doc);

    // a handle added on a stretched note sits at the right source time
    moveNoteEdge (f.track(), f.c, NoteEdge::End, 3.0); // C [2.4,3.0) from src [2.4,2.9)
    addTimeHandle (f.track(), f.c, 2.7);
    CHECK_NEAR (f.note (f.c).timeHandles[0].srcTime, 2.65, 1e-12);

    CHECK (removeTimeHandle (f.track(), f.d, 0).changed);
    CHECK (f.note (f.d).timeHandles.size() == 1);
    CHECK (! removeTimeHandle (f.track(), f.d, 3).changed);
    CHECK (clearTimeHandles (f.track(), { f.c, f.d, f.a }).changed);
    CHECK (f.note (f.c).timeHandles.empty() && f.note (f.d).timeHandles.empty());
    CHECK (! clearTimeHandles (f.track(), { f.c, f.d }).changed);
    CHECK_VALID (f.doc);
}
