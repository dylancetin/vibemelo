#include "Types.h"
#include <algorithm>

namespace vm
{
bool Note::isEdited (double trackOffset) const
{
    const auto differs = [] (double a, double b) { return std::abs (a - b) > 1.0e-9; };
    return differs (start, srcStart + trackOffset) || differs (end, srcEnd + trackOffset) || ! timeHandles.empty()
        || pitchShift != 0.0f || pitchModulation != 1.0f || pitchDrift != 1.0f || formantShift != 0.0f
        || gainDb != 0.0f || fadeIn != 0.0f || fadeOut != 0.0f || attackSpeed != 0.0f || muted;
}

namespace
{
    // Breakpoints (src, dst) of a note's time map, including both ends.
    struct Breakpoints
    {
        std::vector<TimeHandle> pts;
        explicit Breakpoints (const Note& n)
        {
            pts.reserve (n.timeHandles.size() + 2);
            pts.push_back ({ n.srcStart, n.start });
            for (const auto& h : n.timeHandles)
                if (h.srcTime > pts.back().srcTime && h.dstTime > pts.back().dstTime && h.srcTime < n.srcEnd && h.dstTime < n.end)
                    pts.push_back (h);
            pts.push_back ({ n.srcEnd, n.end });
        }
    };

    double lerpMap (double x, double x0, double x1, double y0, double y1)
    {
        return x1 - x0 > 1.0e-12 ? y0 + (y1 - y0) * (x - x0) / (x1 - x0) : y0;
    }
}

double noteSrcTimeAt (const Note& n, double t)
{
    if (t <= n.start) return n.srcStart;
    if (t >= n.end) return n.srcEnd;
    const Breakpoints b (n);
    for (std::size_t i = 1; i < b.pts.size(); ++i)
        if (t <= b.pts[i].dstTime)
            return lerpMap (t, b.pts[i - 1].dstTime, b.pts[i].dstTime, b.pts[i - 1].srcTime, b.pts[i].srcTime);
    return n.srcEnd;
}

double noteTimelineTimeAt (const Note& n, double s)
{
    if (s <= n.srcStart) return n.start;
    if (s >= n.srcEnd) return n.end;
    const Breakpoints b (n);
    for (std::size_t i = 1; i < b.pts.size(); ++i)
        if (s <= b.pts[i].srcTime)
            return lerpMap (s, b.pts[i - 1].srcTime, b.pts[i].srcTime, b.pts[i - 1].dstTime, b.pts[i].dstTime);
    return n.end;
}

// ---- pitch curve -------------------------------------------------------------------------------

NotePitchCurve computeNotePitchCurve (const PitchTrack& pt, const Note& n)
{
    NotePitchCurve c;
    if (pt.hopSeconds <= 0.0 || pt.midi.empty() || n.kind != NoteKind::Pitched || n.srcEnd <= n.srcStart)
        return c;

    const auto numFrames = (long) pt.midi.size();
    long first = (long) std::ceil (n.srcStart / pt.hopSeconds - 1.0e-9);
    long last = (long) std::floor (n.srcEnd / pt.hopSeconds - 1.0e-9);
    first = std::clamp (first, 0L, numFrames - 1);
    last = std::clamp (last, first, numFrames - 1);
    const auto count = (std::size_t) (last - first + 1);

    c.firstFrameTime = double (first) * pt.hopSeconds;
    c.hopSeconds = pt.hopSeconds;
    c.original.resize (count);
    c.valid.resize (count);

    bool any = false;
    for (std::size_t i = 0; i < count; ++i)
    {
        const float m = pt.midi[(std::size_t) first + i];
        c.valid[i] = m > 0.0f;
        c.original[i] = m;
        any = any || c.valid[i];
    }

    if (! any)
    {
        std::fill (c.original.begin(), c.original.end(), n.detectedPitch);
    }
    else
    {
        // fill gaps: hold at the ends, interpolate inside
        long prev = -1;
        for (long i = 0; i < (long) count; ++i)
        {
            if (! c.valid[(std::size_t) i]) continue;
            if (prev < 0)
                for (long k = 0; k < i; ++k) c.original[(std::size_t) k] = c.original[(std::size_t) i];
            else
                for (long k = prev + 1; k < i; ++k)
                {
                    const float a = float (k - prev) / float (i - prev);
                    c.original[(std::size_t) k] = c.original[(std::size_t) prev] * (1.0f - a) + c.original[(std::size_t) i] * a;
                }
            prev = i;
        }
        for (long k = prev + 1; k < (long) count; ++k) c.original[(std::size_t) k] = c.original[(std::size_t) prev];
    }

    // drift = slow component: moving average (about 0.25 s, two passes) of the deviation from the centre.
    std::vector<float> dev (count);
    for (std::size_t i = 0; i < count; ++i) dev[i] = c.original[i] - n.detectedPitch;

    const long half = std::max (1L, (long) std::lround (0.125 / pt.hopSeconds));
    const auto smooth = [half, count] (const std::vector<float>& in)
    {
        std::vector<float> out (count);
        std::vector<double> prefix (count + 1, 0.0);
        for (std::size_t i = 0; i < count; ++i) prefix[i + 1] = prefix[i] + in[i];
        for (long i = 0; i < (long) count; ++i)
        {
            const long a = std::max (0L, i - half), b = std::min ((long) count - 1, i + half);
            out[(std::size_t) i] = float ((prefix[(std::size_t) b + 1] - prefix[(std::size_t) a]) / double (b - a + 1));
        }
        return out;
    };
    c.drift = smooth (smooth (dev));
    c.modulation.resize (count);
    for (std::size_t i = 0; i < count; ++i) c.modulation[i] = dev[i] - c.drift[i];
    return c;
}

float editedPitch (const Note& n, const NotePitchCurve& c, std::size_t i)
{
    if (c.empty()) return n.pitch();
    i = std::min (i, c.size() - 1);
    return n.detectedPitch + n.pitchShift + n.pitchDrift * c.drift[i] + n.pitchModulation * c.modulation[i];
}

namespace
{
    template <typename Fn>
    float sampleCurve (const NotePitchCurve& c, double srcTime, Fn&& at)
    {
        const double pos = std::clamp ((srcTime - c.firstFrameTime) / c.hopSeconds, 0.0, double (c.size() - 1));
        const auto i0 = (std::size_t) pos;
        const auto i1 = std::min (i0 + 1, c.size() - 1);
        const auto a = float (pos - double (i0));
        return at (i0) * (1.0f - a) + at (i1) * a;
    }
}

float editedPitchAtSrcTime (const Note& n, const NotePitchCurve& c, double srcTime)
{
    if (c.empty()) return n.pitch();
    return sampleCurve (c, srcTime, [&] (std::size_t i) { return editedPitch (n, c, i); });
}

float originalPitchAtSrcTime (const Note& n, const NotePitchCurve& c, double srcTime)
{
    if (c.empty()) return n.detectedPitch;
    return sampleCurve (c, srcTime, [&] (std::size_t i) { return c.original[i]; });
}

// ---- tempo -------------------------------------------------------------------------------------

double TempoMap::secondsAtBeat (double beat) const
{
    double seconds = 0.0, lastBeat = 0.0, bpm = tempos.empty() ? 120.0 : tempos.front().bpm;
    for (std::size_t i = 1; i < tempos.size() && tempos[i].beat < beat; ++i)
    {
        seconds += (tempos[i].beat - lastBeat) * 60.0 / bpm;
        lastBeat = tempos[i].beat;
        bpm = tempos[i].bpm;
    }
    return seconds + (beat - lastBeat) * 60.0 / bpm;
}

double TempoMap::beatAtSeconds (double secondsIn) const
{
    double seconds = 0.0, lastBeat = 0.0, bpm = tempos.empty() ? 120.0 : tempos.front().bpm;
    for (std::size_t i = 1; i < tempos.size(); ++i)
    {
        const double segment = (tempos[i].beat - lastBeat) * 60.0 / bpm;
        if (seconds + segment >= secondsIn) break;
        seconds += segment;
        lastBeat = tempos[i].beat;
        bpm = tempos[i].bpm;
    }
    return lastBeat + (secondsIn - seconds) * bpm / 60.0;
}

double TempoMap::bpmAtBeat (double beat) const
{
    double bpm = tempos.empty() ? 120.0 : tempos.front().bpm;
    for (const auto& t : tempos)
        if (t.beat <= beat) bpm = t.bpm;
    return bpm;
}

// ---- lookup ------------------------------------------------------------------------------------

Note* Track::findNote (NoteId noteId)
{
    for (auto& n : notes) if (n.id == noteId) return &n;
    return nullptr;
}
const Note* Track::findNote (NoteId noteId) const
{
    for (auto& n : notes) if (n.id == noteId) return &n;
    return nullptr;
}
void Track::addRemovedSource (double s0, double s1)
{
    if (! (s1 > s0)) return;
    removedSource.push_back ({ s0, s1 });
    std::sort (removedSource.begin(), removedSource.end(), [] (const SourceRange& a, const SourceRange& b) { return a.start < b.start; });
    std::vector<SourceRange> merged;
    for (const auto& r : removedSource)
    {
        if (! merged.empty() && r.start <= merged.back().end) merged.back().end = std::max (merged.back().end, r.end);
        else merged.push_back (r);
    }
    removedSource = std::move (merged);
}

double Track::endTime() const
{
    double e = audio != nullptr ? offset + audio->duration() : offset;
    for (auto& n : notes) e = std::max (e, n.end);
    return e;
}
Track* Document::findTrack (TrackId trackId)
{
    for (auto& t : tracks) if (t.id == trackId) return &t;
    return nullptr;
}
const Track* Document::findTrack (TrackId trackId) const
{
    for (auto& t : tracks) if (t.id == trackId) return &t;
    return nullptr;
}
double Document::endTime() const
{
    double e = 0.0;
    for (auto& t : tracks) e = std::max (e, t.endTime());
    return e;
}
} // namespace vm
