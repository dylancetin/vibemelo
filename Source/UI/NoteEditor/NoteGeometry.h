// Per-note drawing data that does not depend on the view or on the note's edits: the level envelope of the
// note's source audio and its pitch curve. Computed once per note and kept until the note's slice changes, so
// painting, scrolling, zooming and dragging never touch the analysis again.
#pragma once
#include "Core/Model/Types.h"
#include <memory>
#include <unordered_map>
#include <vector>

namespace vm::ui::noteeditor
{
struct NoteShape
{
    // what it was built from
    std::shared_ptr<const PitchTrack> pitchTrack;
    double srcStart = 0.0, srcEnd = 0.0;
    float detectedPitch = 0.0f;
    NoteKind kind = NoteKind::Pitched;

    /** Level of the source audio in dB relative to the loudest stretch of the track, at source times
        t0 + i * dt; the first and last sample sit on the note's ends. */
    double t0 = 0.0, dt = 0.0;
    std::vector<float> levelDb;

    NotePitchCurve curve;
    bool curveBuilt = false;

    /** Loudest level between two source times (clamped to the note). */
    float maxLevelDb (double srcA, double srcB) const;
};

/** Half the drawn thickness of a note, in semitones, for a level in dB relative to the track's loudest. */
float noteHalfThickness (float levelDb);

class NoteGeometryCache
{
public:
    const NoteShape& shape (const Track&, const Note&);
    /** The note's pitch curve (empty for unpitched notes). */
    const NotePitchCurve& curve (const Track&, const Note&);

    /** Forgets notes that are no longer in the document. Call now and then, not on every change. */
    void prune (const Document&);
    void clear();
    std::size_t size() const { return shapes.size(); }

private:
    NoteShape& entry (const Track&, const Note&);
    float referenceRms (const std::shared_ptr<const PitchTrack>&);

    std::unordered_map<NoteId, NoteShape> shapes;
    std::unordered_map<const PitchTrack*, std::pair<std::shared_ptr<const PitchTrack>, float>> references;
    NoteShape empty;
};
} // namespace vm::ui::noteeditor
