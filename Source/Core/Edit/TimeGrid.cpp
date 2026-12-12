#include "Core/Edit/TimeGrid.h"
#include "Core/Edit/Detail.h"
#include <cstdio>
#include <cstdlib>

namespace vm::edit
{
namespace
{
    const double kBeatEps = 1.0e-9;

    TimeSignatureEvent firstSignature (const TempoMap& m)
    {
        return m.signatures.empty() ? TimeSignatureEvent {} : m.signatures.front();
    }

    double beatUnit (const TimeSignatureEvent& s) { return 4.0 / double (std::max (1, s.denominator)); }
}

// ---- bars, beats, ticks --------------------------------------------------------------------------

double barLengthInBeats (const TimeSignatureEvent& s) { return double (std::max (1, s.numerator)) * beatUnit (s); }

TimeSignatureEvent signatureAtBar (const TempoMap& m, int bar)
{
    auto sig = firstSignature (m);
    for (std::size_t i = 1; i < m.signatures.size() && m.signatures[i].bar <= bar; ++i) sig = m.signatures[i];
    return sig;
}

double beatAtBar (const TempoMap& m, int bar)
{
    auto sig = firstSignature (m);
    double beat = 0.0;
    int at = 0;
    for (std::size_t i = 1; i < m.signatures.size() && m.signatures[i].bar < bar; ++i)
    {
        beat += double (m.signatures[i].bar - at) * barLengthInBeats (sig);
        at = m.signatures[i].bar;
        sig = m.signatures[i];
    }
    return beat + double (bar - at) * barLengthInBeats (sig);
}

int barAtBeat (const TempoMap& m, double beat)
{
    auto sig = firstSignature (m);
    double start = 0.0;
    int at = 0;
    for (std::size_t i = 1; i < m.signatures.size(); ++i)
    {
        const double next = start + double (m.signatures[i].bar - at) * barLengthInBeats (sig);
        if (beat < next - kBeatEps) break;
        start = next;
        at = m.signatures[i].bar;
        sig = m.signatures[i];
    }
    return at + int (std::floor ((beat - start) / barLengthInBeats (sig) + kBeatEps));
}

BarBeat barBeatAtBeat (const TempoMap& m, double beat)
{
    BarBeat p;
    p.bar = barAtBeat (m, beat);
    const auto sig = signatureAtBar (m, p.bar);
    const double unit = beatUnit (sig);
    const double into = std::max (0.0, beat - beatAtBar (m, p.bar));
    p.beat = std::min (std::max (1, sig.numerator) - 1, int (std::floor (into / unit + kBeatEps)));
    p.tick = std::max (0.0, (into - double (p.beat) * unit) * kTicksPerQuarter);
    return p;
}

BarBeat barBeatAtSeconds (const TempoMap& m, double seconds) { return barBeatAtBeat (m, m.beatAtSeconds (seconds)); }

double beatOf (const TempoMap& m, const BarBeat& p)
{
    return beatAtBar (m, p.bar) + double (p.beat) * beatUnit (signatureAtBar (m, p.bar)) + p.tick / kTicksPerQuarter;
}

double secondsOf (const TempoMap& m, const BarBeat& p) { return m.secondsAtBeat (beatOf (m, p)); }

std::string formatBarBeat (const BarBeat& p, bool withTicks)
{
    char buf[64];
    if (withTicks) std::snprintf (buf, sizeof (buf), "%d.%d.%03d", p.bar + 1, p.beat + 1, int (std::floor (p.tick + 1.0e-6)));
    else std::snprintf (buf, sizeof (buf), "%d.%d", p.bar + 1, p.beat + 1);
    return buf;
}

std::string formatBarBeat (const TempoMap& m, double seconds, bool withTicks)
{
    const double beat = std::round (m.beatAtSeconds (seconds) * kTicksPerQuarter) / kTicksPerQuarter;
    return formatBarBeat (barBeatAtBeat (m, beat), withTicks);
}

std::optional<BarBeat> parseBarBeat (std::string_view text)
{
    int parts[3] = { 1, 1, 0 };
    int count = 0;
    std::size_t i = 0;
    while (i < text.size() && count < 3)
    {
        while (i < text.size() && text[i] == ' ') ++i;
        bool negative = false;
        if (i < text.size() && text[i] == '-' && count == 0) { negative = true; ++i; }
        if (i >= text.size() || text[i] < '0' || text[i] > '9') return std::nullopt;
        long v = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9' && v < 100000000) v = v * 10 + (text[i++] - '0');
        parts[count++] = int (negative ? -v : v);
        while (i < text.size() && text[i] == ' ') ++i;
        if (i < text.size())
        {
            if (text[i] != '.' && text[i] != ':' && text[i] != '|') return std::nullopt;
            ++i;
            if (i >= text.size()) return std::nullopt;
        }
    }
    if (count == 0 || i < text.size() || parts[1] < 1) return std::nullopt;
    return BarBeat { parts[0] - 1, parts[1] - 1, double (parts[2]) };
}

std::string formatSeconds (double seconds)
{
    if (! std::isfinite (seconds)) return "-";
    const bool negative = seconds < 0.0;
    const long long ms = std::llround (std::abs (seconds) * 1000.0);
    char buf[64];
    std::snprintf (buf, sizeof (buf), "%s%lld:%02d.%03d", negative && ms > 0 ? "-" : "", ms / 60000, int ((ms / 1000) % 60), int (ms % 1000));
    return buf;
}

// ---- grid ----------------------------------------------------------------------------------------

double Grid::lengthInBeats() const
{
    if (division <= 0) return 0.0;
    const double base = 4.0 / double (division);
    return feel == GridFeel::Triplet ? base * 2.0 / 3.0 : feel == GridFeel::Dotted ? base * 1.5 : base;
}

std::string gridName (const Grid& g)
{
    if (g.division <= 0) return "Bar";
    return "1/" + std::to_string (g.division) + (g.feel == GridFeel::Triplet ? "T" : g.feel == GridFeel::Dotted ? "." : "");
}

std::vector<Grid> gridChoices()
{
    std::vector<Grid> out { Grid { 0, GridFeel::Straight } };
    for (auto feel : { GridFeel::Straight, GridFeel::Triplet, GridFeel::Dotted })
        for (int d = 1; d <= 64; d *= 2) out.push_back ({ d, feel });
    return out;
}

double snapBeatToGrid (const TempoMap& m, double beat, const Grid& g)
{
    if (! std::isfinite (beat)) return beat;
    const int bar = barAtBeat (m, beat);
    const double b0 = beatAtBar (m, bar), b1 = beatAtBar (m, bar + 1);
    const double len = g.lengthInBeats();
    if (len <= 0.0) return (beat - b0 <= b1 - beat) ? b0 : b1;

    double line = b0 + std::round ((beat - b0) / len) * len;
    if (line >= b1 - kBeatEps) return b1;
    // the last grid line of a bar can be closer to the bar line than a full step
    const double last = b0 + std::floor ((b1 - b0 - kBeatEps) / len) * len;
    if (line >= last - kBeatEps && b1 - beat < beat - last) return b1;
    return line;
}

double snapTimeToGrid (const TempoMap& m, double seconds, const Grid& g)
{
    return m.secondsAtBeat (snapBeatToGrid (m, m.beatAtSeconds (seconds), g));
}

double nextGridTime (const TempoMap& m, double seconds, const Grid& g, int direction)
{
    const double beat = m.beatAtSeconds (seconds);
    const double eps = 1.0e-7;
    const double len = g.lengthInBeats();
    int bar = barAtBeat (m, beat);
    const double b0 = beatAtBar (m, bar), b1 = beatAtBar (m, bar + 1);
    double result;
    if (direction > 0)
    {
        result = b1;
        if (len > 0.0)
        {
            const double line = b0 + (std::floor ((beat - b0 + eps) / len) + 1.0) * len;
            if (line < b1 - kBeatEps) result = line;
        }
    }
    else
    {
        if (beat - b0 > eps)
        {
            result = b0;
            if (len > 0.0) result = b0 + std::max (0.0, std::ceil ((beat - b0 - eps) / len) - 1.0) * len;
        }
        else
        {
            // on the bar line: the last grid line of the previous bar
            const double p0 = beatAtBar (m, bar - 1);
            result = p0;
            if (len > 0.0) result = p0 + std::floor ((b0 - p0 - kBeatEps) / len) * len;
        }
    }
    return m.secondsAtBeat (result);
}

std::vector<GridLine> gridLines (const TempoMap& m, const Grid& g, double startSeconds, double endSeconds, std::size_t maxLines)
{
    std::vector<GridLine> out;
    if (! (endSeconds >= startSeconds) || ! std::isfinite (startSeconds) || ! std::isfinite (endSeconds)) return out;
    const double beat0 = m.beatAtSeconds (startSeconds), beat1 = m.beatAtSeconds (endSeconds);
    const double len = g.lengthInBeats();
    for (int bar = barAtBeat (m, beat0); out.size() < maxLines; ++bar)
    {
        const double b0 = beatAtBar (m, bar), b1 = beatAtBar (m, bar + 1);
        if (b0 > beat1 + kBeatEps) break;
        const double unit = beatUnit (signatureAtBar (m, bar));
        const int count = len > 0.0 ? std::max (1, int (std::ceil ((b1 - b0 - kBeatEps) / len))) : 1;
        for (int k = 0; k < count && out.size() < maxLines; ++k)
        {
            const double beat = b0 + double (k) * len;
            if (beat < beat0 - kBeatEps || beat > beat1 + kBeatEps) continue;
            const double inBeats = (beat - b0) / unit;
            out.push_back ({ m.secondsAtBeat (beat), beat, bar, k == 0, std::abs (inBeats - std::round (inBeats)) < 1.0e-6 });
        }
    }
    return out;
}

// ---- tempo map editing ---------------------------------------------------------------------------

namespace
{
    double clampBpm (double bpm) { return std::isfinite (bpm) ? std::clamp (bpm, kMinBpm, kMaxBpm) : 120.0; }

    void sanitise (TempoMap& m)
    {
        std::erase_if (m.tempos, [] (const TempoEvent& e) { return ! std::isfinite (e.beat) || ! std::isfinite (e.bpm) || e.beat < 0.0; });
        std::stable_sort (m.tempos.begin(), m.tempos.end(), [] (const TempoEvent& a, const TempoEvent& b) { return a.beat < b.beat; });
        std::vector<TempoEvent> tempos;
        for (auto e : m.tempos)
        {
            e.bpm = clampBpm (e.bpm);
            if (! tempos.empty() && e.beat - tempos.back().beat < 1.0e-9) tempos.back().bpm = e.bpm; // later one wins
            else tempos.push_back (e);
        }
        if (tempos.empty()) tempos.push_back ({});
        tempos.front().beat = 0.0;
        m.tempos = std::move (tempos);

        std::erase_if (m.signatures, [] (const TimeSignatureEvent& s) {
            return s.bar < 0 || s.numerator < 1 || s.numerator > 64 || s.denominator < 1 || s.denominator > 64
                || (s.denominator & (s.denominator - 1)) != 0;
        });
        std::stable_sort (m.signatures.begin(), m.signatures.end(), [] (const TimeSignatureEvent& a, const TimeSignatureEvent& b) { return a.bar < b.bar; });
        std::vector<TimeSignatureEvent> sigs;
        for (const auto& s : m.signatures)
        {
            if (! sigs.empty() && sigs.back().bar == s.bar) sigs.back() = s;
            else sigs.push_back (s);
        }
        if (sigs.empty() || sigs.front().bar != 0)
        {
            TimeSignatureEvent first;
            sigs.insert (sigs.begin(), first);
        }
        m.signatures = std::move (sigs);
    }

    bool sameTempos (const TempoMap& a, const TempoMap& b)
    {
        if (a.tempos.size() != b.tempos.size()) return false;
        for (std::size_t i = 0; i < a.tempos.size(); ++i)
            if (a.tempos[i].beat != b.tempos[i].beat || a.tempos[i].bpm != b.tempos[i].bpm) return false;
        return true;
    }

    bool sameSignatures (const TempoMap& a, const TempoMap& b)
    {
        if (a.signatures.size() != b.signatures.size()) return false;
        for (std::size_t i = 0; i < a.signatures.size(); ++i)
            if (a.signatures[i].bar != b.signatures[i].bar || a.signatures[i].numerator != b.signatures[i].numerator
                || a.signatures[i].denominator != b.signatures[i].denominator)
                return false;
        return true;
    }

    EditResult applyTempoMap (Document& doc, TempoMap next, NoteTiming timing)
    {
        sanitise (next);
        EditResult r;
        const bool temposChanged = ! sameTempos (doc.tempo, next);
        if (! temposChanged && sameSignatures (doc.tempo, next)) return r;
        r.changed = true;
        const TempoMap old = doc.tempo;

        if (temposChanged && timing == NoteTiming::KeepMusicalPosition)
        {
            const auto remap = [&] (double seconds) { return next.secondsAtBeat (old.beatAtSeconds (seconds)); };
            for (auto& t : doc.tracks)
            {
                for (auto& n : t.notes)
                {
                    const double s = remap (n.start), e = remap (n.end);
                    if (s == n.start && e == n.end) continue;
                    r.markDirty (t.id, std::min (n.start, s), std::max (n.end, e));
                    for (auto& h : n.timeHandles) h.dstTime = remap (h.dstTime);
                    n.start = s;
                    n.end = e;
                    detail::sanitiseHandles (n);
                    detail::clampFades (n);
                }
            }
        }
        else if (temposChanged)
        {
            const auto remap = [&] (double beat) { return next.beatAtSeconds (old.secondsAtBeat (beat)); };
            for (auto& c : doc.chords)
            {
                c.startBeat = remap (c.startBeat);
                c.endBeat = remap (c.endBeat);
            }
        }
        doc.tempo = std::move (next);
        return r;
    }
}

int tempoIndexAtBeat (const TempoMap& m, double beat)
{
    int index = 0;
    for (std::size_t i = 1; i < m.tempos.size() && m.tempos[i].beat <= beat; ++i) index = int (i);
    return index;
}

EditResult replaceTempoMap (Document& doc, TempoMap map, NoteTiming timing) { return applyTempoMap (doc, std::move (map), timing); }

EditResult setConstantTempo (Document& doc, double bpm, NoteTiming timing)
{
    if (! std::isfinite (bpm)) return EditResult::failed ("invalid tempo");
    TempoMap next = doc.tempo;
    next.tempos = { TempoEvent { 0.0, clampBpm (bpm) } };
    return applyTempoMap (doc, std::move (next), timing);
}

EditResult insertTempoChange (Document& doc, double beat, double bpm, NoteTiming timing)
{
    if (! std::isfinite (beat) || ! std::isfinite (bpm) || beat < 0.0) return EditResult::failed ("invalid tempo change");
    TempoMap next = doc.tempo;
    next.tempos.push_back ({ beat, bpm }); // sanitise sorts; the later entry replaces one at the same beat
    auto r = applyTempoMap (doc, std::move (next), timing);
    r.index = tempoIndexAtBeat (doc.tempo, beat + 1.0e-9);
    return r;
}

EditResult setTempoChangeBpm (Document& doc, int index, double bpm, NoteTiming timing)
{
    if (index < 0 || index >= int (doc.tempo.tempos.size()) || ! std::isfinite (bpm)) return EditResult::failed ("no such tempo change");
    TempoMap next = doc.tempo;
    next.tempos[(std::size_t) index].bpm = bpm;
    return applyTempoMap (doc, std::move (next), timing);
}

EditResult moveTempoChange (Document& doc, int index, double newBeat, NoteTiming timing)
{
    const auto& tempos = doc.tempo.tempos;
    if (index < 1 || index >= int (tempos.size()) || ! std::isfinite (newBeat)) return EditResult::failed ("this tempo change cannot be moved");
    const double gap = 1.0e-3;
    const double lo = tempos[(std::size_t) index - 1].beat + gap;
    const double hi = index + 1 < int (tempos.size()) ? tempos[(std::size_t) index + 1].beat - gap : 1.0e12;
    if (lo > hi) return EditResult::failed ("no room to move this tempo change");
    TempoMap next = doc.tempo;
    next.tempos[(std::size_t) index].beat = std::clamp (newBeat, lo, hi);
    return applyTempoMap (doc, std::move (next), timing);
}

EditResult removeTempoChange (Document& doc, int index, NoteTiming timing)
{
    if (index < 1 || index >= int (doc.tempo.tempos.size())) return EditResult::failed ("this tempo change cannot be removed");
    TempoMap next = doc.tempo;
    next.tempos.erase (next.tempos.begin() + index);
    return applyTempoMap (doc, std::move (next), timing);
}

EditResult setTimeSignature (Document& doc, int bar, int numerator, int denominator)
{
    if (bar < 0 || numerator < 1 || numerator > 64 || denominator < 1 || denominator > 64 || (denominator & (denominator - 1)) != 0)
        return EditResult::failed ("invalid time signature");
    TempoMap next = doc.tempo;
    next.signatures.push_back ({ bar, numerator, denominator });
    return applyTempoMap (doc, std::move (next), NoteTiming::KeepSeconds);
}

EditResult removeTimeSignature (Document& doc, int bar)
{
    if (bar <= 0) return EditResult::failed ("the first time signature cannot be removed");
    TempoMap next = doc.tempo;
    const auto before = next.signatures.size();
    std::erase_if (next.signatures, [bar] (const TimeSignatureEvent& s) { return s.bar == bar; });
    if (next.signatures.size() == before) return EditResult::failed ("no time signature change at this bar");
    return applyTempoMap (doc, std::move (next), NoteTiming::KeepSeconds);
}
} // namespace vm::edit
