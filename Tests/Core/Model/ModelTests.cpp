#include "Core/Model/Types.h"
#include "TestKit.h"

using namespace vm;

VM_TEST ("note time map is identity when unedited")
{
    Note n;
    n.srcStart = n.start = 1.0;
    n.srcEnd = n.end = 2.0;
    CHECK (! n.isEdited());
    CHECK_NEAR (noteSrcTimeAt (n, 1.25), 1.25, 1e-12);
    CHECK_NEAR (noteTimelineTimeAt (n, 1.75), 1.75, 1e-12);
}

VM_TEST ("note time map follows stretch and handles")
{
    Note n;
    n.srcStart = 1.0; n.srcEnd = 2.0;
    n.start = 3.0; n.end = 5.0; // moved and stretched x2
    CHECK (n.isEdited());
    CHECK_NEAR (noteSrcTimeAt (n, 4.0), 1.5, 1e-12);
    n.timeHandles.push_back ({ 1.5, 3.5 }); // first half plays in 0.5 s, second half in 1.5 s
    CHECK_NEAR (noteSrcTimeAt (n, 3.25), 1.25, 1e-12);
    CHECK_NEAR (noteSrcTimeAt (n, 4.25), 1.75, 1e-12);
    CHECK_NEAR (noteTimelineTimeAt (n, 1.75), 4.25, 1e-12);
    CHECK_NEAR (noteSrcTimeAt (n, 99.0), 2.0, 1e-12);
}

VM_TEST ("pitch curve splits into centre, drift and modulation")
{
    PitchTrack pt;
    pt.hopSeconds = 0.005;
    const int frames = 400; // 2 s
    for (int i = 0; i < frames; ++i)
    {
        const double t = i * pt.hopSeconds;
        // centre 60, slow rise of 0.4 st across the note, 6 Hz vibrato of 0.3 st
        pt.midi.push_back (float (60.0 + 0.4 * (t - 1.0) / 2.0 * 2.0 + 0.3 * std::sin (2.0 * 3.14159265358979 * 6.0 * t)));
        pt.voiced.push_back (1.0f);
        pt.rms.push_back (0.1f);
        pt.sibilance.push_back (0.0f);
    }
    Note n;
    n.srcStart = n.start = 0.0;
    n.srcEnd = n.end = 2.0;
    n.detectedPitch = 60.0f;
    const auto c = computeNotePitchCurve (pt, n);
    CHECK (c.size() > 390);
    const std::size_t mid = c.size() / 2;
    CHECK_NEAR (c.original[mid], n.detectedPitch + c.drift[mid] + c.modulation[mid], 1e-4);
    CHECK_NEAR (editedPitch (n, c, mid), c.original[mid], 1e-4);

    n.pitchModulation = 0.0f; // flatten vibrato: only drift remains, which is small in the middle
    CHECK_NEAR (editedPitch (n, c, mid), 60.0, 0.1);
    n.pitchDrift = 0.0f;
    n.pitchShift = 2.0f;
    for (std::size_t i = 0; i < c.size(); ++i) CHECK_NEAR (editedPitch (n, c, i), 62.0, 1e-4);
}

VM_TEST ("tempo map converts both ways across tempo changes")
{
    TempoMap t;
    t.tempos = { { 0.0, 120.0 }, { 8.0, 60.0 } };
    CHECK_NEAR (t.secondsAtBeat (8.0), 4.0, 1e-12);
    CHECK_NEAR (t.secondsAtBeat (10.0), 6.0, 1e-12);
    CHECK_NEAR (t.beatAtSeconds (6.0), 10.0, 1e-12);
    CHECK_NEAR (t.beatAtSeconds (2.0), 4.0, 1e-12);
    CHECK_NEAR (t.bpmAtBeat (9.0), 60.0, 1e-12);
}
