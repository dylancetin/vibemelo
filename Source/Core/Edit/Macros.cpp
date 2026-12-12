#include "Core/Edit/Macros.h"
#include "Core/Edit/Detail.h"
#include "Core/Edit/NoteOps.h"

namespace vm::edit
{
using namespace detail;

namespace
{
    double fraction (float percent) { return std::isfinite (percent) ? std::clamp (double (percent) / 100.0, 0.0, 1.0) : 0.0; }
}

// ---- pitch ---------------------------------------------------------------------------------------

EditResult correctPitch (const MusicContext& ctx, Track& t, const NoteIds& ids, const CorrectPitchOptions& o)
{
    EditResult r;
    const double centre = fraction (o.centerPercent), drift = fraction (o.driftPercent);
    const auto snap = o.snap == PitchSnap::Off ? PitchSnap::Semitone : o.snap;
    const auto mask = selectionMask (t, ids);
    int skipped = 0;
    for (std::size_t i = 0; i < t.notes.size(); ++i)
    {
        auto& n = t.notes[i];
        if (! mask[i] || n.kind != NoteKind::Pitched) continue;
        if (n.pitchEditedByHand && ! o.includeHandEdited)
        {
            ++skipped;
            continue;
        }
        bool c = false;
        if (centre > 0.0)
        {
            const double base = double (n.pitch());
            const double target = snapPitch (ctx, base, snap, n.start);
            const double corrected = std::clamp (base + (target - base) * centre, double (kMinPitch), double (kMaxPitch));
            c = assign (n.pitchShift, float (corrected - double (n.detectedPitch))) || c;
        }
        if (drift > 0.0) c = assign (n.pitchDrift, float (double (n.pitchDrift) * (1.0 - drift))) || c;
        if (c) markNote (r, t, n);
    }
    r.index = skipped;
    return r;
}

// ---- time ----------------------------------------------------------------------------------------

EditResult quantizeTime (const TempoMap& tempo, Track& t, const NoteIds& ids, const QuantizeOptions& o)
{
    EditResult r;
    const double amount = fraction (o.percent);
    const auto mask = selectionMask (t, ids);
    const auto count = t.notes.size();
    if (amount <= 0.0 || count == 0) return r;

    // wanted shift of each selected note's start
    std::vector<double> shift (count, 0.0);
    std::vector<char> hasTarget (count, 0);
    bool any = false;
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto& n = t.notes[i];
        if (! mask[i] || n.kind != NoteKind::Pitched) continue;
        shift[i] = (snapTimeToGrid (tempo, n.start, o.grid) - n.start) * amount;
        hasTarget[i] = 1;
        any = true;
    }
    // unpitched selected notes travel with the pitched note they lead into, else the one they follow
    for (std::size_t i = count; i-- > 0;)
        if (mask[i] && ! hasTarget[i] && i + 1 < count && mask[i + 1] && hasTarget[i + 1] && joined (t.notes[i], t.notes[i + 1]))
        {
            shift[i] = shift[i + 1];
            hasTarget[i] = 1;
        }
    for (std::size_t i = 1; i < count; ++i)
        if (mask[i] && ! hasTarget[i] && mask[i - 1] && hasTarget[i - 1] && joined (t.notes[i - 1], t.notes[i]))
        {
            shift[i] = shift[i - 1];
            hasTarget[i] = 1;
        }
    if (! any) return r;

    // control points: note starts and ends in time order (a shared boundary is one point)
    struct Point
    {
        double x = 0.0, y = 0.0;
        bool fixed = false;
        double minGap = 0.0; // least distance to the previous point
        double keepLength = -1.0; // >= 0: free end of a moving note, wants to stay this far after the previous point (its start)
    };
    std::vector<Point> pts;
    std::vector<std::size_t> startPt (count), endPt (count);
    const double ratio = 0.25;
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto& n = t.notes[i];
        const bool moves = mask[i] && hasTarget[i];
        if (i > 0 && joined (t.notes[i - 1], n))
        {
            // the start of a note decides what happens to a shared boundary
            auto& p = pts.back();
            p.y = moves ? p.x + shift[i] : p.x;
            p.fixed = ! moves;
            startPt[i] = pts.size() - 1;
        }
        else
        {
            pts.push_back ({ n.start, moves ? n.start + shift[i] : n.start, ! moves, 0.0, -1.0 });
            startPt[i] = pts.size() - 1;
        }
        const double floor = std::max (floorDuration (n), ratio * n.duration());
        pts.push_back ({ n.end, moves ? n.end + shift[i] : n.end, ! moves, std::min (floor, n.duration()), -1.0 });
        endPt[i] = pts.size() - 1;
        // a moving note that is not joined to a successor keeps its length when its start gets pushed
        if (moves && ! (i + 1 < count && joined (n, t.notes[i + 1]))) pts.back().keepLength = n.duration();
    }

    // keep order and minimum lengths: push later points right, then pull earlier points left of fixed ones
    for (std::size_t k = 1; k < pts.size(); ++k)
        if (! pts[k].fixed)
        {
            if (pts[k].keepLength >= 0.0) pts[k].y = pts[k - 1].y + pts[k].keepLength;
            pts[k].y = std::max (pts[k].y, pts[k - 1].y + pts[k].minGap);
        }
    for (std::size_t k = pts.size() - 1; k-- > 0;)
        if (! pts[k].fixed) pts[k].y = std::min (pts[k].y, pts[k + 1].y - pts[k + 1].minGap);

    for (std::size_t i = 0; i < count; ++i)
    {
        auto& n = t.notes[i];
        const double s = pts[startPt[i]].y, e = pts[endPt[i]].y;
        if (s == n.start && e == n.end) continue;
        if (! (e > s)) continue; // cannot happen; never write an invalid note
        markNote (r, t, n);
        setSpan (n, s, e);
        markNote (r, t, n);
    }
    return r;
}

// ---- level ---------------------------------------------------------------------------------------

namespace
{
    bool levelOf (const Note& n, double& db)
    {
        if (n.kind != NoteKind::Pitched || n.muted || ! (n.detectedRms > 1.0e-6f)) return false;
        db = gainToDb (double (n.detectedRms)) + double (n.gainDb);
        return true;
    }
}

bool typicalLevelDb (const Track& t, const NoteIds& ids, double& levelDb)
{
    std::vector<double> levels;
    for (auto i : indicesOf (t, ids))
    {
        double db = 0.0;
        if (levelOf (t.notes[i], db)) levels.push_back (db);
    }
    if (levels.empty()) return false;
    std::sort (levels.begin(), levels.end());
    const auto mid = levels.size() / 2;
    levelDb = levels.size() % 2 == 1 ? levels[mid] : 0.5 * (levels[mid - 1] + levels[mid]);
    return true;
}

EditResult levelNotes (Track& t, const NoteIds& ids, const LevelingOptions& o)
{
    EditResult r;
    const double up = fraction (o.quietUpPercent), down = fraction (o.loudDownPercent);
    double typical = 0.0;
    if ((up <= 0.0 && down <= 0.0) || ! typicalLevelDb (t, ids, typical)) return r;
    for (auto i : indicesOf (t, ids))
    {
        auto& n = t.notes[i];
        double db = 0.0;
        if (! levelOf (n, db)) continue;
        const double diff = typical - db;
        const double gain = double (n.gainDb) + diff * (diff > 0.0 ? up : down);
        if (assign (n.gainDb, float (std::clamp (gain, double (kMinGainDb), double (kMaxGainDb))))) markNote (r, t, n);
    }
    return r;
}

EditResult setSibilantBalance (Track& t, const NoteIds& ids, float amount)
{
    EditResult r;
    if (! std::isfinite (amount)) return r;
    const double a = std::clamp (double (amount), -1.0, 1.0);
    const double db = a >= 0.0 ? a * 12.0 : std::max (double (kMinGainDb), gainToDb (1.0 + a));
    for (auto i : indicesOf (t, ids))
    {
        auto& n = t.notes[i];
        if (n.kind == NoteKind::Sibilant && assign (n.gainDb, float (db))) markNote (r, t, n);
    }
    return r;
}
} // namespace vm::edit
