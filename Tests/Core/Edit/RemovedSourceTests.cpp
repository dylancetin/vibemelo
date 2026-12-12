#include "Core/Edit/Edit.h"
#include "TestKit.h"

using namespace vm;

namespace
{
Track threeNotes()
{
    Track t;
    t.id = 1;
    for (int i = 0; i < 3; ++i)
    {
        Note n;
        n.id = NoteId (10 + i);
        n.srcStart = n.start = double (i);
        n.srcEnd = n.end = double (i) + 1.0;
        n.detectedPitch = 60.0f;
        t.notes.push_back (n);
    }
    return t;
}
}

VM_TEST ("deleting notes records their audio as removed, merged")
{
    auto t = threeNotes();
    CHECK (edit::deleteNotes (t, { 10, 11 }).changed);
    CHECK (t.removedSource.size() == 1);
    CHECK_NEAR (t.removedSource[0].start, 0.0, 1e-12);
    CHECK_NEAR (t.removedSource[0].end, 2.0, 1e-12);
}

VM_TEST ("clearing a range records only the audio cut away")
{
    Document d;
    d.tracks.push_back (threeNotes());
    CHECK (edit::clearRange (d, 1, 0.5, 1.25).changed);
    const auto& r = d.tracks[0].removedSource;
    CHECK (r.size() == 1);
    CHECK_NEAR (r[0].start, 0.5, 1e-9);
    CHECK_NEAR (r[0].end, 1.25, 1e-9);
}
