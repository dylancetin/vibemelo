#include "UI/NoteEditor/NoteGeometry.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace vm::ui::noteeditor
{
namespace
{
    constexpr float kFloorDb = -60.0f;
    constexpr int kMaxSamples = 600;

    float rmsAt (const PitchTrack& pt, double srcTime)
    {
        if (pt.rms.empty() || pt.hopSeconds <= 0.0) return 0.0f;
        const double pos = std::clamp (srcTime / pt.hopSeconds, 0.0, double (pt.rms.size() - 1));
        const auto i = (std::size_t) pos;
        const auto j = std::min (i + 1, pt.rms.size() - 1);
        const auto f = float (pos - double (i));
        return pt.rms[i] + (pt.rms[j] - pt.rms[i]) * f;
    }
}

float NoteShape::maxLevelDb (double srcA, double srcB) const
{
    if (levelDb.empty()) return kFloorDb;
    if (dt <= 0.0) return levelDb.front();
    const double last = double (levelDb.size() - 1);
    const double a = std::clamp ((std::min (srcA, srcB) - t0) / dt, 0.0, last), b = std::clamp ((std::max (srcA, srcB) - t0) / dt, 0.0, last);
    const auto ia = (std::size_t) a, ib = (std::size_t) b;
    if (ib <= ia + 1)
    {
        // inside one or two cells: interpolate at the middle, which keeps slow envelopes smooth when zoomed in
        const double mid = (a + b) * 0.5;
        const auto i = (std::size_t) mid;
        const auto j = std::min (i + 1, levelDb.size() - 1);
        return levelDb[i] + (levelDb[j] - levelDb[i]) * float (mid - double (i));
    }
    float m = levelDb[ia];
    for (std::size_t i = ia + 1; i <= ib; ++i) m = std::max (m, levelDb[i]);
    return m;
}

float noteHalfThickness (float levelDb)
{
    const float amp = std::clamp (1.0f + levelDb / 36.0f, 0.0f, 1.25f);
    return 0.07f + 0.43f * std::pow (amp, 1.5f);
}

float NoteGeometryCache::referenceRms (const std::shared_ptr<const PitchTrack>& pt)
{
    if (pt == nullptr) return 1.0f;
    const auto it = references.find (pt.get());
    if (it != references.end()) return it->second.second;
    // the level that only the loudest few percent of the frames exceed: one stray peak does not thin out everything else
    float ref = 1.0e-4f;
    if (! pt->rms.empty())
    {
        std::vector<float> sorted;
        sorted.reserve (pt->rms.size() / 4 + 1);
        for (std::size_t i = 0; i < pt->rms.size(); i += 4) sorted.push_back (pt->rms[i]);
        const auto nth = sorted.begin() + (std::ptrdiff_t) (double (sorted.size() - 1) * 0.97);
        std::nth_element (sorted.begin(), nth, sorted.end());
        ref = std::max (ref, *nth);
    }
    references[pt.get()] = { pt, ref };
    return ref;
}

NoteShape& NoteGeometryCache::entry (const Track& track, const Note& n)
{
    auto& s = shapes[n.id];
    if (s.pitchTrack == track.pitch && s.srcStart == n.srcStart && s.srcEnd == n.srcEnd && s.detectedPitch == n.detectedPitch
        && s.kind == n.kind && (! s.levelDb.empty() || track.pitch == nullptr))
        return s;

    s = NoteShape();
    s.pitchTrack = track.pitch;
    s.srcStart = n.srcStart;
    s.srcEnd = n.srcEnd;
    s.detectedPitch = n.detectedPitch;
    s.kind = n.kind;
    s.t0 = n.srcStart;

    if (track.pitch == nullptr || track.pitch->rms.empty() || track.pitch->hopSeconds <= 0.0 || n.srcEnd <= n.srcStart)
    {
        s.levelDb.assign (2, -12.0f);
        s.dt = std::max (1.0e-6, n.srcEnd - n.srcStart);
        return s;
    }

    const auto& pt = *track.pitch;
    const float ref = referenceRms (track.pitch);
    const double duration = n.srcEnd - n.srcStart;
    const int count = std::clamp ((int) std::ceil (duration / pt.hopSeconds), 1, kMaxSamples);
    s.dt = duration / double (count);
    s.levelDb.resize ((std::size_t) count + 1);
    const int sub = std::max (1, (int) std::ceil (s.dt / pt.hopSeconds));
    for (int i = 0; i <= count; ++i)
    {
        // the loudest of the frames this sample stands for
        float r = 0.0f;
        for (int k = 0; k < sub; ++k)
        {
            const double t = n.srcStart + (double (i) + (double (k) + 0.5) / double (sub) - 0.5) * s.dt;
            r = std::max (r, rmsAt (pt, std::clamp (t, n.srcStart, n.srcEnd)));
        }
        const float db = r > 1.0e-7f ? 20.0f * std::log10 (r / ref) : kFloorDb;
        s.levelDb[(std::size_t) i] = std::max (kFloorDb, db);
    }
    // light smoothing: the frame-wise level flutters with the pitch period of low voices
    if (s.levelDb.size() >= 5)
    {
        std::vector<float> smooth (s.levelDb.size());
        for (std::size_t i = 0; i < s.levelDb.size(); ++i)
        {
            const float a = s.levelDb[i > 0 ? i - 1 : i], b = s.levelDb[i], c = s.levelDb[std::min (i + 1, s.levelDb.size() - 1)];
            smooth[i] = 0.25f * a + 0.5f * b + 0.25f * c;
        }
        s.levelDb.swap (smooth);
    }
    return s;
}

const NoteShape& NoteGeometryCache::shape (const Track& track, const Note& n) { return entry (track, n); }

const NotePitchCurve& NoteGeometryCache::curve (const Track& track, const Note& n)
{
    if (track.pitch == nullptr || n.kind != NoteKind::Pitched) return empty.curve;
    auto& s = entry (track, n);
    if (! s.curveBuilt)
    {
        s.curve = computeNotePitchCurve (*track.pitch, n);
        s.curveBuilt = true;
    }
    return s.curve;
}

void NoteGeometryCache::prune (const Document& doc)
{
    std::unordered_set<NoteId> alive;
    std::unordered_set<const PitchTrack*> tracks;
    for (const auto& t : doc.tracks)
    {
        tracks.insert (t.pitch.get());
        for (const auto& n : t.notes) alive.insert (n.id);
    }
    std::erase_if (shapes, [&] (const auto& e) { return alive.count (e.first) == 0; });
    std::erase_if (references, [&] (const auto& e) { return tracks.count (e.first) == 0; });
}

void NoteGeometryCache::clear()
{
    shapes.clear();
    references.clear();
}
} // namespace vm::ui::noteeditor
