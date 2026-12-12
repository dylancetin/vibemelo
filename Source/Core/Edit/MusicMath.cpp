#include "Core/Edit/MusicMath.h"
#include "Core/Edit/Chords.h"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace vm::edit
{
namespace
{
    const int kLetterPc[7] = { 0, 2, 4, 5, 7, 9, 11 }; // C D E F G A B
    const char kLetters[] = "CDEFGAB";

    std::string lower (std::string_view s)
    {
        std::string out (s);
        for (auto& c : out) c = char (std::tolower ((unsigned char) c));
        return out;
    }

    double wrap12 (double v)
    {
        v = std::fmod (v, 12.0);
        return v < 0.0 ? v + 12.0 : v;
    }
}

// ---- names ---------------------------------------------------------------------------------------

int wrapPitchClass (int v)
{
    v %= 12;
    return v < 0 ? v + 12 : v;
}

int pitchClassOf (double midi) { return wrapPitchClass (int (std::lround (midi))); }

int octaveOf (int midiNote) { return int (std::floor (double (midiNote) / 12.0)) - 1; }

std::string pitchClassName (int pc, Accidentals acc)
{
    static const char* sharps[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    static const char* flats[12] = { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
    pc = wrapPitchClass (pc);
    return acc == Accidentals::Sharps ? sharps[pc] : flats[pc];
}

bool isMinorLike (const Scale& s)
{
    return scaleContains (s, s.tonic + 3) && ! scaleContains (s, s.tonic + 4);
}

Accidentals accidentalsForKey (const Scale& key)
{
    const bool minor = isMinorLike (key);
    const int parent = wrapPitchClass (key.tonic + (minor ? 3 : 0)); // tonic of the (relative) major key
    const int fifths = (parent * 7) % 12;                            // position on the circle of fifths: C 0, G 1, ... F 11
    if (fifths == 6) return minor ? Accidentals::Flats : Accidentals::Sharps; // F# major, but Eb minor
    return fifths >= 7 ? Accidentals::Flats : Accidentals::Sharps;
}

std::array<std::string, 12> pitchClassNames (const Scale& key)
{
    std::array<std::string, 12> names;
    Accidentals habit = accidentalsForKey (key);
    const auto pcs = scalePitchClasses (key);

    if (pcs.size() == 7)
    {
        // diatonic spelling: one letter per degree; try each possible spelling of the tonic
        int bestCount = 99, bestLetter = -1;
        std::array<int, 7> bestAcc {};
        for (int letter = 0; letter < 7; ++letter)
        {
            const int tonicAcc = ((pcs[0] - kLetterPc[letter] + 18) % 12) - 6;
            if (std::abs (tonicAcc) > 1) continue;
            std::array<int, 7> acc {};
            int count = 0;
            bool ok = true;
            for (int d = 0; d < 7 && ok; ++d)
            {
                acc[(std::size_t) d] = ((pcs[(std::size_t) d] - kLetterPc[(letter + d) % 7] + 18) % 12) - 6;
                ok = std::abs (acc[(std::size_t) d]) <= 1;
                count += std::abs (acc[(std::size_t) d]);
            }
            if (! ok) continue;
            const bool matchesHabit = tonicAcc == 0 || (tonicAcc > 0) == (habit == Accidentals::Sharps);
            if (count < bestCount || (count == bestCount && matchesHabit))
            {
                bestCount = count;
                bestLetter = letter;
                bestAcc = acc;
            }
        }
        if (bestLetter >= 0)
        {
            int sharps = 0, flats = 0;
            for (int d = 0; d < 7; ++d)
            {
                const int a = bestAcc[(std::size_t) d];
                std::string n (1, kLetters[(bestLetter + d) % 7]);
                if (a > 0) { n += '#'; ++sharps; }
                if (a < 0) { n += 'b'; ++flats; }
                names[(std::size_t) pcs[(std::size_t) d]] = n;
            }
            if (sharps != flats) habit = sharps > flats ? Accidentals::Sharps : Accidentals::Flats;
        }
    }

    for (int pc = 0; pc < 12; ++pc)
        if (names[(std::size_t) pc].empty()) names[(std::size_t) pc] = pitchClassName (pc, habit);
    return names;
}

std::string pitchClassName (int pc, const Scale& key) { return pitchClassNames (key)[(std::size_t) wrapPitchClass (pc)]; }

std::string noteName (int midiNote, const Scale& key)
{
    return pitchClassName (midiNote, key) + std::to_string (octaveOf (midiNote));
}

std::string noteName (int midiNote, Accidentals acc)
{
    return pitchClassName (midiNote, acc) + std::to_string (octaveOf (midiNote));
}

std::string keyName (const Scale& s) { return pitchClassName (s.tonic, s) + " " + s.name; }

std::string formatCents (double cents)
{
    const long c = std::lround (cents);
    return (c > 0 ? "+" : "") + std::to_string (c) + " ct";
}

PitchReadout describePitch (double midi, const Scale& key, const Tuning& tuning)
{
    PitchReadout r;
    r.midiNote = nearestTunedNote (tuning, midi);
    r.cents = (midi - tunedPitch (tuning, r.midiNote)) * 100.0;
    r.name = noteName (r.midiNote, key);
    r.hz = midiToHz (midi);
    return r;
}

// ---- scales --------------------------------------------------------------------------------------

const std::vector<ScalePreset>& scalePresets()
{
    static const std::vector<ScalePreset> presets = [] {
        const auto st = [] (std::initializer_list<int> semis) {
            std::vector<float> cents;
            for (int s : semis) cents.push_back (float (s * 100));
            return cents;
        };
        return std::vector<ScalePreset> {
            { "Major", st ({ 0, 2, 4, 5, 7, 9, 11 }) },
            { "Minor", st ({ 0, 2, 3, 5, 7, 8, 10 }) },
            { "Harmonic Minor", st ({ 0, 2, 3, 5, 7, 8, 11 }) },
            { "Melodic Minor", st ({ 0, 2, 3, 5, 7, 9, 11 }) },
            { "Dorian", st ({ 0, 2, 3, 5, 7, 9, 10 }) },
            { "Phrygian", st ({ 0, 1, 3, 5, 7, 8, 10 }) },
            { "Lydian", st ({ 0, 2, 4, 6, 7, 9, 11 }) },
            { "Mixolydian", st ({ 0, 2, 4, 5, 7, 9, 10 }) },
            { "Locrian", st ({ 0, 1, 3, 5, 6, 8, 10 }) },
            { "Major Pentatonic", st ({ 0, 2, 4, 7, 9 }) },
            { "Minor Pentatonic", st ({ 0, 3, 5, 7, 10 }) },
            { "Blues", st ({ 0, 3, 5, 6, 7, 10 }) },
            { "Major Blues", st ({ 0, 2, 3, 4, 7, 9 }) },
            { "Whole Tone", st ({ 0, 2, 4, 6, 8, 10 }) },
            { "Chromatic", st ({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }) },
            { "Diminished (Whole-Half)", st ({ 0, 2, 3, 5, 6, 8, 9, 11 }) },
            { "Diminished (Half-Whole)", st ({ 0, 1, 3, 4, 6, 7, 9, 10 }) },
            { "Harmonic Major", st ({ 0, 2, 4, 5, 7, 8, 11 }) },
            { "Phrygian Dominant", st ({ 0, 1, 4, 5, 7, 8, 10 }) },
            { "Hungarian Minor", st ({ 0, 2, 3, 6, 7, 8, 11 }) },
            { "Double Harmonic", st ({ 0, 1, 4, 5, 7, 8, 11 }) },
            { "Lydian Dominant", st ({ 0, 2, 4, 6, 7, 9, 10 }) },
            { "Altered", st ({ 0, 1, 3, 4, 6, 8, 10 }) },
            { "Bebop Dominant", st ({ 0, 2, 4, 5, 7, 9, 10, 11 }) },
        };
    }();
    return presets;
}

const ScalePreset* findScalePreset (std::string_view name)
{
    auto wanted = lower (name);
    if (wanted == "ionian") wanted = "major";
    if (wanted == "aeolian" || wanted == "natural minor") wanted = "minor";
    for (const auto& p : scalePresets())
        if (lower (p.name) == wanted) return &p;
    return nullptr;
}

Scale makeScale (int tonic, std::string_view presetName)
{
    const auto* p = findScalePreset (presetName);
    if (p == nullptr) p = &scalePresets().front();
    Scale s;
    s.tonic = wrapPitchClass (tonic);
    s.name = p->name;
    s.degreeCents = p->degreeCents;
    return s;
}

Scale makeScale (int tonic, std::string name, std::vector<float> degreeCents)
{
    Scale s;
    s.tonic = wrapPitchClass (tonic);
    s.name = std::move (name);
    std::vector<float> d;
    d.push_back (0.0f);
    for (float c : degreeCents)
    {
        if (! std::isfinite (c)) continue;
        c = std::fmod (c, 1200.0f);
        if (c < 0.0f) c += 1200.0f;
        d.push_back (c);
    }
    std::sort (d.begin(), d.end());
    d.erase (std::unique (d.begin(), d.end(), [] (float a, float b) { return std::abs (a - b) < 0.01f; }), d.end());
    s.degreeCents = std::move (d);
    return s;
}

std::vector<int> scalePitchClasses (const Scale& s)
{
    std::vector<int> pcs;
    for (float c : s.degreeCents)
    {
        const int pc = wrapPitchClass (s.tonic + int (std::lround (c / 100.0f)));
        if (std::find (pcs.begin(), pcs.end(), pc) == pcs.end()) pcs.push_back (pc);
    }
    return pcs;
}

bool scaleContains (const Scale& s, int pitchClass)
{
    const auto pcs = scalePitchClasses (s);
    return std::find (pcs.begin(), pcs.end(), wrapPitchClass (pitchClass)) != pcs.end();
}

Scale relativeKey (const Scale& s)
{
    const auto* major = findScalePreset ("Major");
    const auto* minor = findScalePreset ("Minor");
    if (s.degreeCents == major->degreeCents) return makeScale (s.tonic + 9, "Minor");
    if (s.degreeCents == minor->degreeCents) return makeScale (s.tonic + 3, "Major");
    return s;
}

// ---- tunings -------------------------------------------------------------------------------------

const std::vector<TuningPreset>& tuningPresets()
{
    static const std::vector<TuningPreset> presets = [] {
        const auto fromRatios = [] (std::array<double, 12> ratios) {
            for (auto& r : ratios) r = 1200.0 * std::log2 (r);
            return ratios;
        };
        std::array<double, 12> equal {};
        for (int i = 0; i < 12; ++i) equal[(std::size_t) i] = 100.0 * i;

        // quarter-comma meantone: a chain of fifths narrowed so that major thirds are pure, Eb .. G#
        std::array<double, 12> meantone {};
        const double fifth = 1200.0 * std::log2 (std::pow (5.0, 0.25));
        for (int k = -3; k <= 8; ++k)
        {
            double c = std::fmod (k * fifth, 1200.0);
            if (c < 0.0) c += 1200.0;
            meantone[(std::size_t) wrapPitchClass (7 * k)] = c;
        }

        return std::vector<TuningPreset> {
            { "Equal Temperament", equal },
            { "Just Intonation", fromRatios ({ 1.0, 16.0 / 15, 9.0 / 8, 6.0 / 5, 5.0 / 4, 4.0 / 3, 45.0 / 32, 3.0 / 2, 8.0 / 5, 5.0 / 3, 9.0 / 5, 15.0 / 8 }) },
            { "Pythagorean", fromRatios ({ 1.0, 256.0 / 243, 9.0 / 8, 32.0 / 27, 81.0 / 64, 4.0 / 3, 729.0 / 512, 3.0 / 2, 128.0 / 81, 27.0 / 16, 16.0 / 9, 243.0 / 128 }) },
            { "Quarter-Comma Meantone", meantone },
            { "Werckmeister III", { 0.0, 90.225, 192.180, 294.135, 390.225, 498.045, 588.270, 696.090, 792.180, 888.270, 996.090, 1092.180 } },
            { "Kirnberger III", { 0.0, 90.225, 193.157, 294.135, 386.314, 498.045, 590.224, 696.578, 792.180, 889.735, 996.090, 1088.269 } },
            { "Vallotti", { 0.0, 94.135, 196.090, 298.045, 392.180, 501.955, 592.180, 698.045, 796.090, 894.135, 1000.0, 1090.225 } },
        };
    }();
    return presets;
}

const TuningPreset* findTuningPreset (std::string_view name)
{
    const auto wanted = lower (name);
    for (const auto& p : tuningPresets())
        if (lower (p.name) == wanted) return &p;
    return nullptr;
}

Tuning makeTuning (std::string_view presetName, int rootPitchClass, double referenceHz)
{
    const auto* p = findTuningPreset (presetName);
    if (p == nullptr) p = &tuningPresets().front();
    const int root = wrapPitchClass (rootPitchClass);

    Tuning t;
    t.name = p->name;
    t.referenceHz = (std::isfinite (referenceHz) && referenceHz > 0.0) ? referenceHz : 440.0;
    std::array<double, 12> off {};
    for (int pc = 0; pc < 12; ++pc)
    {
        const int step = wrapPitchClass (pc - root);
        off[(std::size_t) pc] = p->centsFromRoot[(std::size_t) step] - 100.0 * step;
    }
    const double a = off[9];
    for (int pc = 0; pc < 12; ++pc) t.centsOffset[(std::size_t) pc] = float (off[(std::size_t) pc] - a);
    return t;
}

double referenceShift (const Tuning& t)
{
    return (t.referenceHz > 0.0 && std::isfinite (t.referenceHz)) ? 12.0 * std::log2 (t.referenceHz / 440.0) : 0.0;
}

double tunedPitch (const Tuning& t, int midiNote)
{
    return double (midiNote) + double (t.centsOffset[(std::size_t) wrapPitchClass (midiNote)]) / 100.0 + referenceShift (t);
}

double tunedHz (const Tuning& t, int midiNote) { return midiToHz (tunedPitch (t, midiNote)); }

int nearestTunedNote (const Tuning& t, double midi)
{
    const int base = int (std::lround (midi - referenceShift (t)));
    int best = base;
    double bestDist = 1.0e9;
    for (int n = base - 1; n <= base + 1; ++n)
    {
        const double d = std::abs (tunedPitch (t, n) - midi);
        if (d < bestDist - 1.0e-9)
        {
            bestDist = d;
            best = n;
        }
    }
    return best;
}

// ---- snapping ------------------------------------------------------------------------------------

namespace
{
    std::vector<double> finish (std::vector<double> t)
    {
        std::sort (t.begin(), t.end());
        t.erase (std::unique (t.begin(), t.end(), [] (double a, double b) { return std::abs (a - b) < 1.0e-6; }), t.end());
        return t;
    }

    std::vector<double> semitoneTargets (const Tuning& tuning, const std::vector<int>& pcs)
    {
        std::vector<double> t;
        for (int pc : pcs) t.push_back (wrap12 (double (pc) + double (tuning.centsOffset[(std::size_t) wrapPitchClass (pc)]) / 100.0));
        return finish (std::move (t));
    }

    std::vector<double> scaleTargets (const Scale& scale, const Tuning& tuning)
    {
        std::vector<double> t;
        for (float degree : scale.degreeCents)
        {
            // a degree is its nearest semitone (which takes that note's tuning offset) plus a microtonal remainder
            const double cents = 100.0 * scale.tonic + double (degree);
            const double nearest = std::round (cents / 100.0);
            const int pc = wrapPitchClass (int (nearest));
            t.push_back (wrap12 ((cents + double (tuning.centsOffset[(std::size_t) pc])) / 100.0));
        }
        if (t.empty()) return semitoneTargets (tuning, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 });
        return finish (std::move (t));
    }
}

std::vector<double> snapTargets (const MusicContext& ctx, PitchSnap snap, double timeSeconds)
{
    switch (snap)
    {
        case PitchSnap::Off: return {};
        case PitchSnap::Semitone: return semitoneTargets (ctx.tuning, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 });
        case PitchSnap::Scale: return scaleTargets (ctx.scale, ctx.tuning);
        case PitchSnap::ChordTones:
        case PitchSnap::ChordScale:
        {
            const auto* chord = chordAtBeat (ctx.chords, ctx.tempo.beatAtSeconds (timeSeconds));
            if (chord == nullptr) return scaleTargets (ctx.scale, ctx.tuning);
            if (snap == PitchSnap::ChordTones) return semitoneTargets (ctx.tuning, chordPitchClasses (*chord));
            return scaleTargets (chordScale (*chord, &ctx.scale), ctx.tuning);
        }
    }
    return {};
}

namespace
{
    double nearestTarget (const std::vector<double>& targets, double x)
    {
        const double octave = 12.0 * std::floor (x / 12.0);
        double best = x, bestDist = 1.0e18;
        for (int k = -1; k <= 1; ++k)
            for (double t : targets)
            {
                const double c = octave + 12.0 * k + t;
                const double d = std::abs (c - x);
                if (d < bestDist - 1.0e-9) // candidates ascend, so the lower one wins a tie
                {
                    bestDist = d;
                    best = c;
                }
            }
        return best;
    }

    double neighbourTarget (const std::vector<double>& targets, double x, bool up)
    {
        const double eps = 1.0e-6;
        const double octave = 12.0 * std::floor (x / 12.0);
        double best = x;
        bool found = false;
        for (int k = -1; k <= 1; ++k)
            for (double t : targets)
            {
                const double c = octave + 12.0 * k + t;
                if (up ? (c > x + eps && (! found || c < best)) : (c < x - eps && (! found || c > best)))
                {
                    best = c;
                    found = true;
                }
            }
        return best;
    }
}

double snapPitch (const MusicContext& ctx, double midi, PitchSnap snap, double timeSeconds)
{
    const auto targets = snapTargets (ctx, snap, timeSeconds);
    if (targets.empty() || ! std::isfinite (midi)) return midi;
    const double shift = referenceShift (ctx.tuning);
    return nearestTarget (targets, midi - shift) + shift;
}

double steppedPitch (const MusicContext& ctx, double midi, int steps, PitchSnap snap, double timeSeconds)
{
    const auto targets = snapTargets (ctx, snap, timeSeconds);
    if (targets.empty() || ! std::isfinite (midi)) return midi + double (steps);
    const double shift = referenceShift (ctx.tuning);
    double x = midi - shift;
    for (int i = 0; i < std::abs (steps); ++i) x = neighbourTarget (targets, x, steps > 0);
    return x + shift;
}

std::vector<double> allowedPitches (const MusicContext& ctx, PitchSnap snap, double lowMidi, double highMidi, double timeSeconds)
{
    std::vector<double> out;
    const auto targets = snapTargets (ctx, snap, timeSeconds);
    if (targets.empty() || ! (highMidi >= lowMidi) || highMidi - lowMidi > 1000.0) return out;
    const double shift = referenceShift (ctx.tuning);
    for (double octave = 12.0 * (std::floor ((lowMidi - shift) / 12.0) - 1.0); octave <= highMidi - shift + 12.0; octave += 12.0)
        for (double t : targets)
        {
            const double p = octave + t + shift;
            if (p >= lowMidi - 1.0e-9 && p <= highMidi + 1.0e-9) out.push_back (p);
        }
    std::sort (out.begin(), out.end());
    return out;
}
} // namespace vm::edit
