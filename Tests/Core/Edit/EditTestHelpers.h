// Shared fixtures for the edit tests.
#pragma once
#include "Core/Edit/Edit.h"
#include "TestKit.h"
#include <string>

namespace edittest
{
using namespace vm;
using namespace vm::edit;

inline Note makeNote (Document& doc, double start, double end, float pitch = 60.0f, NoteKind kind = NoteKind::Pitched)
{
    Note n;
    n.id = doc.newId();
    n.kind = kind;
    n.srcStart = n.start = start;
    n.srcEnd = n.end = end;
    n.detectedPitch = kind == NoteKind::Pitched ? pitch : 0.0f;
    n.detectedRms = 0.1f;
    n.detectedPeak = 0.2f;
    return n;
}

/** The standard fixture: one track with
      A [0,1) 60.3   B [1,2) 62.1 (joined to A)   C [2.4,2.9) 64   S [3,3.2) sibilant   D [4,5) 67 */
struct Fixture
{
    Document doc;
    TrackId trackId = 0;
    NoteId a = 0, b = 0, c = 0, s = 0, d = 0;

    Fixture()
    {
        trackId = addTrack (doc, "Lead");
        auto& t = track();
        t.notes.push_back (makeNote (doc, 0.0, 1.0, 60.3f));
        t.notes.push_back (makeNote (doc, 1.0, 2.0, 62.1f));
        t.notes.push_back (makeNote (doc, 2.4, 2.9, 64.0f));
        t.notes.push_back (makeNote (doc, 3.0, 3.2, 0.0f, NoteKind::Sibilant));
        t.notes.push_back (makeNote (doc, 4.0, 5.0, 67.0f));
        a = t.notes[0].id; b = t.notes[1].id; c = t.notes[2].id; s = t.notes[3].id; d = t.notes[4].id;
    }

    Track& track() { return *doc.findTrack (trackId); }
    Note& note (NoteId id) { return *track().findNote (id); }
};

inline void checkValid (const Document& doc, const char* file, int line)
{
    const auto problem = validateDocument (doc);
    if (! problem.empty()) vmtest::fail (file, line, "invalid document: " + problem);
}
} // namespace edittest

#define CHECK_VALID(doc) edittest::checkValid (doc, __FILE__, __LINE__)
#define CHECK_EQ_STR(a, b) \
    do { const std::string vmA = (a), vmB = (b); \
         if (vmA != vmB) vmtest::fail (__FILE__, __LINE__, std::string (#a " == " #b "  got \"") + vmA + "\" vs \"" + vmB + "\""); } while (false)
