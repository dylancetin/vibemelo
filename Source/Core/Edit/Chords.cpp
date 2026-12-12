#include "Core/Edit/Chords.h"
#include "Core/Edit/MusicMath.h"
#include <algorithm>
#include <cctype>
#include <cstring>

namespace vm::edit
{
namespace
{
    const char kHalfDim = '\x01'; // ø
    const char kDelta = '\x02';   // Δ

    /** Replaces the Unicode symbols used in chord charts with single ASCII characters and trims spaces. */
    std::string normalise (std::string_view in)
    {
        static const struct { const char* utf8; const char* ascii; } table[] = {
            { "\xE2\x99\xAF", "#" }, { "\xE2\x99\xAD", "b" }, { "\xC3\xB8", "\x01" }, { "\xC3\x98", "\x01" },
            { "\xCE\x94", "\x02" }, { "\xE2\x96\xB3", "\x02" }, { "\xC2\xB0", "o" }, { "\xE2\x88\x92", "-" },
        };
        std::string out;
        for (std::size_t i = 0; i < in.size();)
        {
            bool replaced = false;
            for (const auto& e : table)
            {
                const auto len = std::strlen (e.utf8);
                if (in.compare (i, len, e.utf8) == 0)
                {
                    out += e.ascii;
                    i += len;
                    replaced = true;
                    break;
                }
            }
            if (! replaced) out += in[i++];
        }
        const auto first = out.find_first_not_of (" \t");
        if (first == std::string::npos) return {};
        const auto last = out.find_last_not_of (" \t");
        return out.substr (first, last - first + 1);
    }

    /** Parses a note name at s[i]; advances i. */
    bool parseRoot (const std::string& s, std::size_t& i, int& pitchClass, bool& lowerCase)
    {
        if (i >= s.size()) return false;
        static const int letterPc[7] = { 9, 11, 0, 2, 4, 5, 7 }; // A B C D E F G
        const char c = s[i];
        const char up = char (std::toupper ((unsigned char) c));
        if (up < 'A' || up > 'G') return false;
        lowerCase = c != up;
        int pc = letterPc[up - 'A'];
        ++i;
        if (i < s.size() && s[i] == '#') { ++pc; ++i; }
        else if (i < s.size() && s[i] == 'b') { --pc; ++i; }
        pitchClass = wrapPitchClass (pc);
        return true;
    }

    void tidy (ChordSpec& c)
    {
        // a diminished seventh on anything but a diminished triad is a sixth
        if (c.seventh == ChordSpec::Seventh::Diminished && ! (c.third == ChordSpec::Third::Minor && c.fifth == ChordSpec::Fifth::Diminished))
        {
            c.seventh = ChordSpec::Seventh::None;
            c.sixth = true;
        }
        if (c.seventh == ChordSpec::Seventh::None || c.seventh == ChordSpec::Seventh::Diminished) c.extension = 0;
        if (c.extension >= 9) c.add9 = false;
        if (c.extension >= 11) c.add11 = false;
    }

    std::optional<ChordSpec> parseNormalisedQuality (const std::string& q, bool minorByDefault)
    {
        using Third = ChordSpec::Third;
        using Fifth = ChordSpec::Fifth;
        using Seventh = ChordSpec::Seventh;

        ChordSpec c;
        if (minorByDefault) c.third = Third::Minor;
        std::size_t i = 0;
        bool first = true, ok = true;

        const auto starts = [&] (const char* s) { return q.compare (i, std::strlen (s), s) == 0; };
        const auto digitAt = [&] (std::size_t p) { return p < q.size() && std::isdigit ((unsigned char) q[p]) != 0; };
        const auto readNumber = [&] () -> int {
            if (! digitAt (i)) return -1;
            int v = 0;
            while (digitAt (i) && v < 1000) v = v * 10 + (q[i++] - '0');
            return v;
        };
        const auto stack = [&] (int n, Seventh kind) { // 7, 9, 11, 13
            if (c.seventh == Seventh::None || kind == Seventh::Major) c.seventh = kind;
            if (n > 7) c.extension = std::max (c.extension, n);
        };
        const auto number = [&] (int n) {
            switch (n)
            {
                case 2: c.add9 = true; break;
                case 4: c.third = Third::Sus4; break;
                case 5: c.third = Third::None; break;
                case 6: c.sixth = true; break;
                case 69: c.sixth = true; c.add9 = true; break;
                case 7: case 9: case 11: case 13: stack (n, Seventh::Minor); break;
                default: ok = false;
            }
        };
        const auto major = [&] (bool sevenIfBare) {
            const int n = readNumber();
            if (n == -1)
            {
                if (sevenIfBare) c.seventh = Seventh::Major;
                else if (c.third == Third::Minor && first) c.third = Third::Major;
            }
            else if (n == 6) c.sixth = true;
            else if (n == 7 || n == 9 || n == 11 || n == 13) stack (n, Seventh::Major);
            else ok = false;
        };
        const auto alter = [&] (bool sharp, int n) {
            if (n == 5) c.fifth = sharp ? Fifth::Augmented : Fifth::Diminished;
            else if (n == 9) (sharp ? c.sharp9 : c.flat9) = true;
            else if (n == 11 && sharp) c.sharp11 = true;
            else if (n == 13 && ! sharp) c.flat13 = true;
            else ok = false;
        };

        while (ok && i < q.size())
        {
            const char ch = q[i];
            if (ch == ' ' || ch == '(' || ch == ')' || ch == ',') { ++i; continue; }

            if (starts ("maj") || starts ("Maj") || starts ("MAJ")) { i += 3; major (false); }
            else if (starts ("min") || starts ("Min") || starts ("MIN")) { i += 3; c.third = Third::Minor; }
            else if (starts ("ma") && (i + 2 == q.size() || digitAt (i + 2))) { i += 2; major (false); }
            else if (starts ("mi") && (i + 2 == q.size() || digitAt (i + 2))) { i += 2; c.third = Third::Minor; }
            else if (starts ("dim"))
            {
                i += 3;
                c.third = Third::Minor;
                c.fifth = Fifth::Diminished;
                const int n = readNumber();
                if (n == 7) c.seventh = Seventh::Diminished;
                else if (n != -1) ok = false;
            }
            else if (starts ("aug")) { i += 3; c.fifth = Fifth::Augmented; if (c.third == Third::Minor) c.third = Third::Major; }
            else if (starts ("sus"))
            {
                i += 3;
                const int n = readNumber();
                if (n == 2) c.third = Third::Sus2;
                else if (n == 4 || n == -1) c.third = Third::Sus4;
                else ok = false;
            }
            else if (starts ("add"))
            {
                i += 3;
                const int n = readNumber();
                if (n == 9 || n == 2) c.add9 = true;
                else if (n == 11 || n == 4) c.add11 = true;
                else if (n == 13 || n == 6) c.sixth = true;
                else ok = false;
            }
            else if (starts ("no3") || starts ("omit3")) { i += starts ("no3") ? 3 : 5; c.third = Third::None; }
            else if (ch == 'm') { ++i; c.third = Third::Minor; }
            else if (ch == 'M') { ++i; major (false); }
            else if (ch == kDelta || ch == '^') { ++i; major (true); }
            else if (ch == kHalfDim)
            {
                ++i;
                c.third = Third::Minor;
                c.fifth = Fifth::Diminished;
                const int n = readNumber();
                if (n == -1 || n == 7) c.seventh = Seventh::Minor;
                else if (n == 9 || n == 11) stack (n, Seventh::Minor);
                else ok = false;
            }
            else if (ch == 'o')
            {
                ++i;
                c.third = Third::Minor;
                c.fifth = Fifth::Diminished;
                const int n = readNumber();
                if (n == 7) c.seventh = Seventh::Diminished;
                else if (n != -1) ok = false;
            }
            else if (ch == '+')
            {
                ++i;
                if (digitAt (i) && q[i] != '7') alter (true, readNumber());
                else { c.fifth = Fifth::Augmented; if (c.third == Third::Minor) c.third = Third::Major; }
            }
            else if (ch == '-')
            {
                ++i;
                if (! first && digitAt (i)) alter (false, readNumber());
                else c.third = Third::Minor;
            }
            else if (ch == 'b' || ch == '#') { ++i; alter (ch == '#', readNumber()); }
            else if (ch == '/')
            {
                ++i;
                if (readNumber() == 9) c.add9 = true;
                else ok = false;
            }
            else if (digitAt (i)) number (readNumber());
            else ok = false;

            first = false;
        }

        if (! ok) return std::nullopt;
        tidy (c);
        return c;
    }
}

std::optional<ChordSpec> parseChordQuality (std::string_view text, bool minorByDefault)
{
    return parseNormalisedQuality (normalise (text), minorByDefault);
}

std::string formatChordQuality (const ChordSpec& in)
{
    using Third = ChordSpec::Third;
    using Fifth = ChordSpec::Fifth;
    using Seventh = ChordSpec::Seventh;

    ChordSpec c = in;
    tidy (c);

    const bool plain = c.fifth == Fifth::Perfect && c.seventh == Seventh::None && ! c.sixth && ! c.flat9 && ! c.sharp9
                    && ! c.sharp11 && ! c.flat13 && ! c.add9 && ! c.add11;
    if (c.third == Third::None && plain) return "5";

    const std::string num = std::to_string (c.extension > 0 ? c.extension : 7);
    std::string s;
    bool fifthDone = false, sixthDone = false;

    if (c.third == Third::Minor && c.fifth == Fifth::Diminished && c.seventh != Seventh::Major)
    {
        if (c.seventh == Seventh::Diminished) s = "dim7";
        else if (c.seventh == Seventh::Minor) s = "m" + num + "b5";
        else s = "dim";
        fifthDone = true;
    }
    else if (c.third == Third::Major && c.fifth == Fifth::Augmented)
    {
        s = "aug";
        if (c.seventh == Seventh::Minor) s += num;
        if (c.seventh == Seventh::Major) s += "maj" + num;
        fifthDone = true;
    }
    else
    {
        if (c.third == Third::Minor) s = "m";
        if (c.seventh == Seventh::Minor) s += num;
        else if (c.seventh == Seventh::Major) s += (c.third == Third::Minor ? "Maj" : "maj") + num;
        else if (c.sixth) { s += "6"; sixthDone = true; }
    }

    if (c.third == Third::Sus2) s += "sus2";
    if (c.third == Third::Sus4) s += "sus4";
    if (! fifthDone && c.fifth == Fifth::Diminished) s += "b5";
    if (! fifthDone && c.fifth == Fifth::Augmented) s += "#5";
    if (c.flat9) s += "b9";
    if (c.sharp9) s += "#9";
    if (c.sharp11) s += "#11";
    if (c.flat13) s += "b13";
    if (c.add9) s += "add9";
    if (c.add11) s += "add11";
    if (c.sixth && ! sixthDone) s += "add13";
    if (c.third == Third::None) s += "no3";
    // "Cb5" would read as C-flat: an alteration directly after the root is written in parentheses
    if (! s.empty() && (s[0] == 'b' || s[0] == '#')) s = "(" + s + ")";
    return s;
}

ChordSpec chordSpecOf (const ChordEvent& e)
{
    return parseChordQuality (e.quality).value_or (ChordSpec {});
}

std::optional<ChordEvent> parseChord (std::string_view symbol)
{
    const std::string s = normalise (symbol);
    std::size_t i = 0;
    ChordEvent e;
    bool lowerCase = false;
    if (! parseRoot (s, i, e.root, lowerCase)) return std::nullopt;

    std::string quality = s.substr (i);
    if (const auto slash = quality.rfind ('/'); slash != std::string::npos)
    {
        const std::string tail = normalise (quality.substr (slash + 1));
        std::size_t j = 0;
        int bass = 0;
        bool bassLower = false;
        if (parseRoot (tail, j, bass, bassLower) && j == tail.size())
        {
            e.bass = bass == e.root ? -1 : bass;
            quality = quality.substr (0, slash);
        }
    }

    const auto spec = parseNormalisedQuality (normalise (quality), lowerCase);
    if (! spec) return std::nullopt;
    e.quality = formatChordQuality (*spec);
    return e;
}

std::string formatChord (const ChordEvent& e, const Scale* key, ChordNotation notation)
{
    static const char* common[12] = { "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    const auto name = [&] (int pc) { return key != nullptr ? pitchClassName (pc, *key) : std::string (common[wrapPitchClass (pc)]); };

    const auto spec = chordSpecOf (e);
    std::string quality = formatChordQuality (spec);
    std::string root = name (e.root);

    if (notation == ChordNotation::LowercaseMinor && spec.third == ChordSpec::Third::Minor && ! quality.empty() && quality[0] == 'm'
        && quality.compare (0, 4, "mMaj") != 0)
    {
        root[0] = char (std::tolower ((unsigned char) root[0]));
        quality = "-" + quality.substr (1);
    }

    std::string out = root + quality;
    if (e.bass >= 0 && wrapPitchClass (e.bass) != wrapPitchClass (e.root)) out += "/" + name (e.bass);
    return out;
}

std::vector<int> chordIntervals (const ChordSpec& in)
{
    using Third = ChordSpec::Third;
    using Fifth = ChordSpec::Fifth;
    using Seventh = ChordSpec::Seventh;

    ChordSpec c = in;
    tidy (c);
    std::vector<int> v { 0 };
    switch (c.third)
    {
        case Third::Minor: v.push_back (3); break;
        case Third::Major: v.push_back (4); break;
        case Third::Sus2: v.push_back (2); break;
        case Third::Sus4: v.push_back (5); break;
        case Third::None: break;
    }
    v.push_back (c.fifth == Fifth::Perfect ? 7 : c.fifth == Fifth::Diminished ? 6 : 8);
    if (c.sixth) v.push_back (9);
    if (c.seventh == Seventh::Minor) v.push_back (10);
    if (c.seventh == Seventh::Major) v.push_back (11);
    if (c.seventh == Seventh::Diminished) v.push_back (9);

    if (c.flat9) v.push_back (13);
    if (c.sharp9) v.push_back (15);
    if (c.add9 || (c.extension >= 9 && ! c.flat9 && ! c.sharp9)) v.push_back (14);
    if (c.sharp11) v.push_back (18);
    // the natural 11th is left out of a 13th chord with a major third, where it clashes
    if (c.add11 || (c.extension >= 11 && ! c.sharp11 && ! (c.extension == 13 && c.third == Third::Major))) v.push_back (17);
    if (c.flat13) v.push_back (20);
    if (c.extension == 13 && ! c.flat13) v.push_back (21);

    std::sort (v.begin(), v.end());
    v.erase (std::unique (v.begin(), v.end()), v.end());
    return v;
}

std::vector<int> chordPitchClasses (const ChordEvent& e)
{
    std::vector<int> pcs;
    const auto add = [&] (int pc) {
        pc = wrapPitchClass (pc);
        if (std::find (pcs.begin(), pcs.end(), pc) == pcs.end()) pcs.push_back (pc);
    };
    for (int interval : chordIntervals (chordSpecOf (e))) add (e.root + interval);
    if (e.bass >= 0) add (e.bass);
    return pcs;
}

Scale chordScale (const ChordEvent& e, const Scale* key)
{
    using Third = ChordSpec::Third;
    using Fifth = ChordSpec::Fifth;
    using Seventh = ChordSpec::Seventh;

    const auto spec = chordSpecOf (e);
    if (key != nullptr)
    {
        bool diatonic = true;
        for (int interval : chordIntervals (spec)) diatonic = diatonic && scaleContains (*key, e.root + interval);
        if (diatonic) return *key;
    }

    const char* name = "Major";
    const bool sharp11 = spec.sharp11 || (spec.fifth == Fifth::Diminished && spec.third == Third::Major);
    if (spec.third == Third::Minor && spec.fifth == Fifth::Diminished)
        name = spec.seventh == Seventh::Minor ? "Locrian" : "Diminished (Whole-Half)";
    else if (spec.fifth == Fifth::Augmented)
        name = "Whole Tone";
    else if (spec.third == Third::None)
        name = "Major Pentatonic";
    else if (spec.third == Third::Minor)
        name = spec.seventh == Seventh::Major ? "Melodic Minor" : (spec.seventh == Seventh::Minor || spec.sixth) ? "Dorian" : "Minor";
    else if (spec.seventh == Seventh::Minor)
        name = (spec.sharp9 || spec.flat13) ? "Altered" : spec.flat9 ? "Phrygian Dominant" : sharp11 ? "Lydian Dominant" : "Mixolydian";
    else if (sharp11)
        name = "Lydian";
    else if (spec.third == Third::Sus4)
        name = "Mixolydian";
    return makeScale (e.root, name);
}

int chordIndexAtBeat (const std::vector<ChordEvent>& chords, double beat)
{
    for (std::size_t i = 0; i < chords.size(); ++i)
        if (beat >= chords[i].startBeat && beat < chords[i].endBeat) return int (i);
    return -1;
}

const ChordEvent* chordAtBeat (const std::vector<ChordEvent>& chords, double beat)
{
    const int i = chordIndexAtBeat (chords, beat);
    return i >= 0 ? &chords[(std::size_t) i] : nullptr;
}
} // namespace vm::edit
