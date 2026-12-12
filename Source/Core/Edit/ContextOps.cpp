#include "Core/Edit/ContextOps.h"
#include <algorithm>
#include <cmath>

namespace vm::edit
{
namespace
{
    EditResult changed()
    {
        EditResult r;
        r.changed = true;
        return r;
    }

    bool sameScale (const Scale& a, const Scale& b)
    {
        return a.tonic == b.tonic && a.name == b.name && a.degreeCents == b.degreeCents;
    }

    bool sameChordSymbol (const ChordEvent& a, const ChordEvent& b)
    {
        return a.root == b.root && a.quality == b.quality && a.bass == b.bass;
    }

    bool validIndex (const Document& doc, int i) { return i >= 0 && i < int (doc.chords.size()); }

    ChordEvent tidyChord (ChordEvent c)
    {
        c.root = wrapPitchClass (c.root);
        c.bass = c.bass < 0 ? -1 : wrapPitchClass (c.bass);
        if (c.bass == c.root) c.bass = -1;
        if (const auto spec = parseChordQuality (c.quality)) c.quality = formatChordQuality (*spec);
        return c;
    }

    /** Frees [a, b) on the chord track. */
    void clearChordRange (std::vector<ChordEvent>& chords, double a, double b)
    {
        std::vector<ChordEvent> out;
        for (const auto& c : chords)
        {
            if (c.endBeat <= a || c.startBeat >= b)
            {
                out.push_back (c);
                continue;
            }
            if (a - c.startBeat >= kMinChordBeats)
            {
                auto left = c;
                left.endBeat = a;
                out.push_back (left);
            }
            if (c.endBeat - b >= kMinChordBeats)
            {
                auto right = c;
                right.startBeat = b;
                out.push_back (right);
            }
        }
        chords = std::move (out);
    }

    const double kTouch = 1.0e-6; // beats
}

// ---- key, scale, tuning --------------------------------------------------------------------------

EditResult setScale (Document& doc, const Scale& s)
{
    const Scale next = makeScale (s.tonic, s.name, s.degreeCents);
    if (sameScale (doc.scale, next)) return {};
    doc.scale = next;
    return changed();
}

EditResult setKey (Document& doc, int tonic, std::string_view presetName)
{
    if (findScalePreset (presetName) == nullptr) return EditResult::failed ("unknown scale");
    return setScale (doc, makeScale (tonic, presetName));
}

EditResult transposeKey (Document& doc, int semitones)
{
    Scale next = doc.scale;
    next.tonic = wrapPitchClass (next.tonic + semitones);
    return setScale (doc, next);
}

EditResult setScaleDegree (Document& doc, int index, float cents)
{
    auto d = doc.scale.degreeCents;
    if (index < 1 || index >= int (d.size()) || ! std::isfinite (cents)) return EditResult::failed ("no such scale degree");
    const auto i = (std::size_t) index;
    const float lo = d[i - 1] + 1.0f, hi = (i + 1 < d.size() ? d[i + 1] : 1200.0f) - 1.0f;
    if (lo > hi) return {};
    const float value = std::clamp (cents, lo, hi);
    if (value == d[i]) return {};
    d[i] = value;
    return setScale (doc, makeScale (doc.scale.tonic, "Custom", d));
}

EditResult addScaleDegree (Document& doc, float cents)
{
    if (! std::isfinite (cents) || cents <= 0.0f || cents >= 1200.0f) return EditResult::failed ("degree must be between 0 and 1200 cents");
    auto d = doc.scale.degreeCents;
    for (float existing : d)
        if (std::abs (existing - cents) < 1.0f) return {};
    d.push_back (cents);
    auto r = setScale (doc, makeScale (doc.scale.tonic, "Custom", d));
    const auto& now = doc.scale.degreeCents;
    r.index = int (std::find (now.begin(), now.end(), cents) - now.begin());
    return r;
}

EditResult removeScaleDegree (Document& doc, int index)
{
    auto d = doc.scale.degreeCents;
    if (index < 1 || index >= int (d.size())) return EditResult::failed ("no such scale degree");
    d.erase (d.begin() + index);
    return setScale (doc, makeScale (doc.scale.tonic, "Custom", d));
}

EditResult setTuning (Document& doc, const Tuning& tuning)
{
    Tuning next = tuning;
    if (! std::isfinite (next.referenceHz) || next.referenceHz <= 0.0) next.referenceHz = 440.0;
    next.referenceHz = std::clamp (next.referenceHz, 220.0, 880.0);
    for (auto& c : next.centsOffset)
        c = std::isfinite (c) ? std::clamp (c, -100.0f, 100.0f) : 0.0f;
    if (next.referenceHz == doc.tuning.referenceHz && next.name == doc.tuning.name && next.centsOffset == doc.tuning.centsOffset) return {};
    doc.tuning = next;
    return changed();
}

EditResult setTuningPreset (Document& doc, std::string_view presetName, int rootPitchClass)
{
    if (findTuningPreset (presetName) == nullptr) return EditResult::failed ("unknown tuning");
    return setTuning (doc, makeTuning (presetName, rootPitchClass, doc.tuning.referenceHz));
}

EditResult setReferencePitch (Document& doc, double hz)
{
    if (! std::isfinite (hz)) return EditResult::failed ("invalid reference pitch");
    Tuning next = doc.tuning;
    next.referenceHz = hz;
    return setTuning (doc, next);
}

// ---- chord track ---------------------------------------------------------------------------------

EditResult setChord (Document& doc, double startBeat, double endBeat, const ChordEvent& chord)
{
    if (! std::isfinite (startBeat) || ! std::isfinite (endBeat) || endBeat - startBeat < kMinChordBeats)
        return EditResult::failed ("chord too short");
    ChordEvent c = tidyChord (chord);
    c.startBeat = startBeat;
    c.endBeat = endBeat;
    clearChordRange (doc.chords, startBeat, endBeat);
    const auto pos = std::find_if (doc.chords.begin(), doc.chords.end(), [&] (const ChordEvent& e) { return e.startBeat >= endBeat; });
    auto r = changed();
    r.index = int (pos - doc.chords.begin());
    doc.chords.insert (pos, c);
    return r;
}

EditResult setChord (Document& doc, double startBeat, double endBeat, std::string_view symbol)
{
    const auto parsed = parseChord (symbol);
    if (! parsed) return EditResult::failed ("not a chord symbol");
    return setChord (doc, startBeat, endBeat, *parsed);
}

EditResult replaceChord (Document& doc, int index, std::string_view symbol)
{
    if (! validIndex (doc, index)) return EditResult::failed ("no such chord");
    const auto parsed = parseChord (symbol);
    if (! parsed) return EditResult::failed ("not a chord symbol");
    auto& c = doc.chords[(std::size_t) index];
    EditResult r;
    r.index = index;
    if (sameChordSymbol (c, *parsed)) return r;
    c.root = parsed->root;
    c.quality = parsed->quality;
    c.bass = parsed->bass;
    r.changed = true;
    return r;
}

EditResult splitChord (Document& doc, int index, double beat)
{
    if (! validIndex (doc, index) || ! std::isfinite (beat)) return EditResult::failed ("no such chord");
    auto& c = doc.chords[(std::size_t) index];
    if (beat - c.startBeat < kMinChordBeats || c.endBeat - beat < kMinChordBeats) return EditResult::failed ("too close to the chord's end to split");
    ChordEvent right = c;
    right.startBeat = beat;
    c.endBeat = beat;
    doc.chords.insert (doc.chords.begin() + index + 1, right);
    auto r = changed();
    r.index = index + 1;
    return r;
}

EditResult mergeChords (Document& doc, int first, int last)
{
    if (first > last) std::swap (first, last);
    if (! validIndex (doc, first) || ! validIndex (doc, last)) return EditResult::failed ("no such chord");
    EditResult r;
    r.index = first;
    if (first == last) return r;
    doc.chords[(std::size_t) first].endBeat = doc.chords[(std::size_t) last].endBeat;
    doc.chords.erase (doc.chords.begin() + first + 1, doc.chords.begin() + last + 1);
    r.changed = true;
    return r;
}

EditResult moveChordStart (Document& doc, int index, double newBeat)
{
    if (! validIndex (doc, index) || ! std::isfinite (newBeat)) return EditResult::failed ("no such chord");
    auto& c = doc.chords[(std::size_t) index];
    ChordEvent* prev = index > 0 ? &doc.chords[(std::size_t) index - 1] : nullptr;
    const bool touching = prev != nullptr && std::abs (prev->endBeat - c.startBeat) <= kTouch;
    const double lo = prev == nullptr ? -1.0e12 : touching ? prev->startBeat + kMinChordBeats : prev->endBeat;
    const double hi = c.endBeat - kMinChordBeats;
    EditResult r;
    r.index = index;
    if (lo > hi) return r;
    const double target = std::clamp (newBeat, std::min (lo, c.startBeat), std::max (hi, c.startBeat));
    if (target == c.startBeat) return r;
    c.startBeat = target;
    if (touching) prev->endBeat = target;
    r.changed = true;
    return r;
}

EditResult moveChordEnd (Document& doc, int index, double newBeat)
{
    if (! validIndex (doc, index) || ! std::isfinite (newBeat)) return EditResult::failed ("no such chord");
    auto& c = doc.chords[(std::size_t) index];
    ChordEvent* next = index + 1 < int (doc.chords.size()) ? &doc.chords[(std::size_t) index + 1] : nullptr;
    const bool touching = next != nullptr && std::abs (next->startBeat - c.endBeat) <= kTouch;
    const double hi = next == nullptr ? 1.0e12 : touching ? next->endBeat - kMinChordBeats : next->startBeat;
    const double lo = c.startBeat + kMinChordBeats;
    EditResult r;
    r.index = index;
    if (lo > hi) return r;
    const double target = std::clamp (newBeat, std::min (lo, c.endBeat), std::max (hi, c.endBeat));
    if (target == c.endBeat) return r;
    c.endBeat = target;
    if (touching) next->startBeat = target;
    r.changed = true;
    return r;
}

EditResult removeChord (Document& doc, int index)
{
    if (! validIndex (doc, index)) return EditResult::failed ("no such chord");
    doc.chords.erase (doc.chords.begin() + index);
    return changed();
}

EditResult clearChords (Document& doc)
{
    if (doc.chords.empty()) return {};
    doc.chords.clear();
    return changed();
}

EditResult replaceChords (Document& doc, std::vector<ChordEvent> chords)
{
    std::erase_if (chords, [] (const ChordEvent& c) {
        return ! std::isfinite (c.startBeat) || ! std::isfinite (c.endBeat) || ! (c.endBeat > c.startBeat);
    });
    std::stable_sort (chords.begin(), chords.end(), [] (const ChordEvent& a, const ChordEvent& b) { return a.startBeat < b.startBeat; });
    std::vector<ChordEvent> out;
    for (auto& c : chords)
    {
        c = tidyChord (c);
        if (! out.empty() && c.startBeat < out.back().endBeat) c.startBeat = out.back().endBeat; // later chord gives way
        if (c.endBeat > c.startBeat) out.push_back (c);
    }
    const bool same = out.size() == doc.chords.size()
                   && std::equal (out.begin(), out.end(), doc.chords.begin(), [] (const ChordEvent& a, const ChordEvent& b) {
                          return a.startBeat == b.startBeat && a.endBeat == b.endBeat && sameChordSymbol (a, b);
                      });
    if (same) return {};
    doc.chords = std::move (out);
    return changed();
}

EditResult transposeChords (Document& doc, int semitones, double startBeat, double endBeat)
{
    EditResult r;
    if (wrapPitchClass (semitones) == 0) return r;
    for (auto& c : doc.chords)
    {
        if (! (c.endBeat > startBeat && c.startBeat < endBeat)) continue;
        c.root = wrapPitchClass (c.root + semitones);
        if (c.bass >= 0) c.bass = wrapPitchClass (c.bass + semitones);
        r.changed = true;
    }
    return r;
}

EditResult transposeKeyAndChords (Document& doc, int semitones)
{
    auto r = transposeKey (doc, semitones);
    r.merge (transposeChords (doc, semitones));
    return r;
}
} // namespace vm::edit
