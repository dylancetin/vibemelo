// Key and chord estimation from notes.
#include "Analysis.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace vm
{
namespace
{
    using Profile = std::array<double, 12>;

    int pitchClass (float pitch)
    {
        return (((int) std::lround (pitch)) % 12 + 12) % 12;
    }

    double correlation (const Profile& a, const Profile& b, int shift) // b rotated so that its index 0 sits on `shift`
    {
        double ma = 0.0, mb = 0.0;
        for (int i = 0; i < 12; ++i) { ma += a[(std::size_t) i]; mb += b[(std::size_t) i]; }
        ma /= 12.0; mb /= 12.0;
        double num = 0.0, da = 0.0, db = 0.0;
        for (int i = 0; i < 12; ++i)
        {
            const double x = a[(std::size_t) ((i + shift) % 12)] - ma, y = b[(std::size_t) i] - mb;
            num += x * y; da += x * x; db += y * y;
        }
        return da > 0.0 && db > 0.0 ? num / std::sqrt (da * db) : 0.0;
    }

    // ---- chords ----
    struct ChordType
    {
        const char* quality;
        std::array<int, 4> tones; // intervals above the root, -1 = unused
        int size;
    };
    const ChordType kChordTypes[] = {
        { "",     { 0, 4, 7, -1 }, 3 },
        { "m",    { 0, 3, 7, -1 }, 3 },
        { "dim",  { 0, 3, 6, -1 }, 3 },
        { "aug",  { 0, 4, 8, -1 }, 3 },
        { "7",    { 0, 4, 7, 10 }, 4 },
        { "m7",   { 0, 3, 7, 10 }, 4 },
        { "maj7", { 0, 4, 7, 11 }, 4 },
        { "m7b5", { 0, 3, 6, 10 }, 4 },
    };

    struct ChordGuess
    {
        bool valid = false;
        int root = 0;
        const char* quality = "";
        int bass = -1;
        double score = 0.0;
        bool sameChord (const ChordGuess& o) const { return valid && o.valid && root == o.root && bass == o.bass && std::string (quality) == o.quality; }
    };

    struct SpanNote { double startBeat, endBeat; float pitch; };

    ChordGuess guessChord (const std::vector<SpanNote>& notes, double a, double b)
    {
        ChordGuess g;
        Profile w {};
        double total = 0.0;
        std::array<double, 128> perPitch {};
        for (const auto& n : notes)
        {
            const double overlap = std::min (b, n.endBeat) - std::max (a, n.startBeat);
            if (overlap <= 0.0) continue;
            w[(std::size_t) pitchClass (n.pitch)] += overlap;
            perPitch[(std::size_t) std::clamp ((int) std::lround (n.pitch), 0, 127)] += overlap;
            total += overlap;
        }
        if (total < 0.2 * (b - a)) return g; // hardly anything sounding
        for (auto& v : w) v /= total;

        constexpr double present = 0.04;
        int distinct = 0;
        for (double v : w) distinct += v >= present ? 1 : 0;
        if (distinct < 3) return g;

        // lowest pitch that sounds for a meaningful time
        int bassPc = -1;
        for (std::size_t p = 0; p < perPitch.size(); ++p)
            if (perPitch[p] >= present * total) { bassPc = (int) (p % 12); break; }

        for (int root = 0; root < 12; ++root)
            for (const auto& type : kChordTypes)
            {
                double in = 0.0;
                int found = 0;
                bool hasBass = false;
                for (int k = 0; k < type.size; ++k)
                {
                    const int pc = (root + type.tones[(std::size_t) k]) % 12;
                    in += w[(std::size_t) pc];
                    found += w[(std::size_t) pc] >= present ? 1 : 0;
                    hasBass = hasBass || pc == bassPc;
                }
                if (found < type.size) continue; // every chord tone must be heard
                double score = in - 0.5 * (1.0 - in);        // notes outside the chord count against it
                score += 0.15 * w[(std::size_t) root];         // a chord is felt on its root
                if (root == bassPc) score += 0.12;             // ... especially in the bass
                else if (! hasBass) score -= 0.05;
                if (type.size == 4) score -= 0.06;             // a seventh needs real evidence
                if (std::string (type.quality) == "dim" || std::string (type.quality) == "aug") score -= 0.03;
                if (! g.valid || score > g.score)
                {
                    g.valid = true;
                    g.root = root;
                    g.quality = type.quality;
                    g.bass = hasBass && bassPc != root ? bassPc : -1;
                    g.score = score;
                }
            }
        if (g.valid && g.score < 0.45) g.valid = false;
        return g;
    }
}

KeyEstimate detectKey (const std::vector<const Track*>& tracks)
{
    // Krumhansl-Kessler key profiles
    static const Profile major { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    static const Profile minor { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };

    // A whole take can sit off the 440 Hz grid. Find that offset first (circular mean of the notes' deviation
    // from the nearest semitone); otherwise notes halfway between two pitch classes blur the profile.
    double total = 0.0, cs = 0.0, sn = 0.0;
    for (const auto* track : tracks)
    {
        if (track == nullptr) continue;
        for (const auto& n : track->notes)
        {
            if (n.kind != NoteKind::Pitched || n.muted || n.pitch() <= 0.0f) continue;
            const double d = std::max (0.0, n.duration()), phase = 2.0 * 3.14159265358979323846 * double (n.pitch());
            cs += d * std::cos (phase);
            sn += d * std::sin (phase);
            total += d;
        }
    }
    KeyEstimate result;
    if (total <= 0.0) return result;
    // only trust the offset when the notes agree on it
    const double agreement = std::sqrt (cs * cs + sn * sn) / total;
    const double offset = agreement > 0.3 ? std::atan2 (sn, cs) / (2.0 * 3.14159265358979323846) : 0.0; // semitones, -0.5..0.5
    result.tuningOffsetCents = float (100.0 * offset);

    Profile hist {};
    for (const auto* track : tracks)
    {
        if (track == nullptr) continue;
        for (const auto& n : track->notes)
        {
            if (n.kind != NoteKind::Pitched || n.muted || n.pitch() <= 0.0f) continue;
            const double d = std::max (0.0, n.duration());
            // a note between two pitch classes counts for both
            const double pitch = double (n.pitch()) - offset, fl = std::floor (pitch), frac = pitch - fl;
            const int pc = (((int) fl) % 12 + 12) % 12;
            hist[(std::size_t) pc] += d * (1.0 - frac);
            hist[(std::size_t) ((pc + 1) % 12)] += d * frac;
        }
    }

    double best = -2.0, second = -2.0;
    int bestTonic = 0;
    bool bestMinor = false;
    for (int tonic = 0; tonic < 12; ++tonic)
        for (int m = 0; m < 2; ++m)
        {
            const double r = correlation (hist, m ? minor : major, tonic);
            if (r > best) { second = best; best = r; bestTonic = tonic; bestMinor = m != 0; }
            else if (r > second) second = r;
        }

    result.scale.tonic = bestTonic;
    if (bestMinor)
    {
        result.scale.name = "Minor";
        result.scale.degreeCents = { 0, 200, 300, 500, 700, 800, 1000 };
    }
    else
    {
        result.scale.name = "Major";
        result.scale.degreeCents = { 0, 200, 400, 500, 700, 900, 1100 };
    }
    // confident when the fit is good and clearly better than the runner-up
    const double margin = std::clamp ((best - second) / 0.15, 0.0, 1.0);
    result.confidence = float (std::clamp (best, 0.0, 1.0) * (0.5 + 0.5 * margin));
    return result;
}

std::vector<ChordEvent> detectChords (const std::vector<const Track*>& tracks, const TempoMap& tempo)
{
    std::vector<ChordEvent> chords;
    std::vector<SpanNote> notes;
    double firstBeat = 1.0e300, lastBeat = -1.0e300;
    for (const auto* track : tracks)
    {
        if (track == nullptr) continue;
        for (const auto& n : track->notes)
        {
            if (n.kind != NoteKind::Pitched || n.muted || n.pitch() <= 0.0f || n.end <= n.start) continue;
            const SpanNote s { tempo.beatAtSeconds (n.start), tempo.beatAtSeconds (n.end), n.pitch() };
            notes.push_back (s);
            firstBeat = std::min (firstBeat, s.startBeat);
            lastBeat = std::max (lastBeat, s.endBeat);
        }
    }
    if (notes.empty()) return chords;

    const auto add = [&chords] (const ChordGuess& g, double a, double b)
    {
        if (! g.valid) return;
        if (! chords.empty())
        {
            auto& last = chords.back();
            if (std::abs (last.endBeat - a) < 1.0e-9 && last.root == g.root && last.bass == g.bass && last.quality == g.quality)
            {
                last.endBeat = b;
                return;
            }
        }
        ChordEvent c;
        c.startBeat = a;
        c.endBeat = b;
        c.root = g.root;
        c.quality = g.quality;
        c.bass = g.bass;
        chords.push_back (c);
    };

    // walk the bars of the tempo map
    std::size_t sig = 0;
    double barStart = 0.0;
    for (int bar = 0; barStart < lastBeat && bar < 1000000; ++bar)
    {
        while (sig + 1 < tempo.signatures.size() && tempo.signatures[sig + 1].bar <= bar) ++sig;
        int num = 4, den = 4;
        if (! tempo.signatures.empty())
        {
            num = std::max (1, tempo.signatures[sig].numerator);
            den = std::max (1, tempo.signatures[sig].denominator);
        }
        const double barLen = double (num) * 4.0 / double (den);
        const double barEnd = barStart + barLen;
        if (barEnd > firstBeat)
        {
            const auto whole = guessChord (notes, barStart, barEnd);
            bool split = false;
            if (num % 2 == 0)
            {
                const double mid = barStart + 0.5 * barLen;
                const auto h1 = guessChord (notes, barStart, mid), h2 = guessChord (notes, mid, barEnd);
                // two chords in the bar when both halves are clear and differ, or when the bar as a whole is not
                if ((h1.valid && h2.valid && ! h1.sameChord (h2) && (! whole.valid || 0.5 * (h1.score + h2.score) > whole.score + 0.05))
                    || (! whole.valid && (h1.valid || h2.valid)))
                {
                    add (h1, barStart, mid);
                    add (h2, mid, barEnd);
                    split = true;
                }
            }
            if (! split) add (whole, barStart, barEnd);
        }
        barStart = barEnd;
    }
    return chords;
}
} // namespace vm
