#include "UI/NoteEditor/EditorCommon.h"

namespace vm::ui::noteeditor
{
juce::ValueTree editorState (AppContext& ctx) { return ctx.session.uiState().getOrCreateChildWithName ("NoteEditor", nullptr); }

edit::PitchSnap pitchSnapMode (AppContext& ctx)
{
    switch (ctx.session.snap().pitchSnap)
    {
        case vm::PitchSnap::Off: return edit::PitchSnap::Off;
        case vm::PitchSnap::Semitone: return edit::PitchSnap::Semitone;
        case vm::PitchSnap::Scale: break;
    }
    return bool (editorState (ctx).getProperty (ids::pitchSnapChord, false)) ? edit::PitchSnap::ChordTones : edit::PitchSnap::Scale;
}

void setPitchSnapMode (AppContext& ctx, edit::PitchSnap mode)
{
    auto s = ctx.session.snap();
    const bool chord = mode == edit::PitchSnap::ChordTones || mode == edit::PitchSnap::ChordScale;
    s.pitchSnap = mode == edit::PitchSnap::Off ? vm::PitchSnap::Off
                : mode == edit::PitchSnap::Semitone ? vm::PitchSnap::Semitone : vm::PitchSnap::Scale;
    editorState (ctx).setProperty (ids::pitchSnapChord, chord, nullptr);
    ctx.session.setSnap (s);
}

PitchLabels pitchLabels (AppContext& ctx)
{
    return int (editorState (ctx).getProperty (ids::pitchLabels, 0)) == 1 ? PitchLabels::Degrees : PitchLabels::NoteNames;
}

void setPitchLabels (AppContext& ctx, PitchLabels l) { editorState (ctx).setProperty (ids::pitchLabels, int (l), nullptr); }

namespace
{
    double secondsPerQuarterAtCentre (const AppContext& ctx, double widthPixels)
    {
        const auto& tempo = ctx.session.document().tempo;
        const double centre = std::max (0.0, ctx.view.timeForX (widthPixels * 0.5));
        return 60.0 / std::max (1.0, tempo.bpmAtBeat (tempo.beatAtSeconds (centre)));
    }
}

edit::Grid snapGrid (const AppContext& ctx)
{
    const auto& s = ctx.session.snap();
    edit::Grid g;
    g.feel = s.gridTriplets ? edit::GridFeel::Triplet : edit::GridFeel::Straight;
    if (s.gridBeats > 0.0)
    {
        if (s.gridBeats >= 8.0) { g.division = 0; g.feel = edit::GridFeel::Straight; return g; }
        int division = 1;
        while (division < 64 && 4.0 / double (division) > s.gridBeats * 1.01) division *= 2;
        g.division = division;
        return g;
    }
    // follow the zoom: the finest straight subdivision whose lines are at least 14 px apart
    const double pxPerQuarter = secondsPerQuarterAtCentre (ctx, 800.0) * ctx.view.pixelsPerSecond;
    int division = 1;
    while (division < 64 && pxPerQuarter * 4.0 / double (division * 2) * (s.gridTriplets ? 2.0 / 3.0 : 1.0) >= 14.0) division *= 2;
    g.division = division;
    return g;
}

bool timeSnapActive (const AppContext& ctx, const juce::ModifierKeys& mods) { return ctx.session.snap().timeSnap && ! fineModifier (mods); }

double snapTime (const AppContext& ctx, double seconds, const juce::ModifierKeys& mods)
{
    return timeSnapActive (ctx, mods) ? edit::snapTimeToGrid (ctx.session.document().tempo, seconds, snapGrid (ctx)) : seconds;
}

VisibleGrid visibleGrid (const AppContext& ctx, double widthPixels)
{
    VisibleGrid out;
    const auto& tempo = ctx.session.document().tempo;
    const double t0 = std::max (0.0, ctx.view.timeForX (0.0)), t1 = ctx.view.timeForX (widthPixels);
    if (t1 <= t0) return out;

    const double pxPerQuarter = secondsPerQuarterAtCentre (ctx, widthPixels) * ctx.view.pixelsPerSecond;
    const auto sig = edit::signatureAtBar (tempo, edit::barAtBeat (tempo, tempo.beatAtSeconds ((t0 + t1) * 0.5)));
    const double barPx = edit::barLengthInBeats (sig) * pxPerQuarter;
    const double beatPx = 4.0 / double (std::max (1, sig.denominator)) * pxPerQuarter;
    const auto grid = snapGrid (ctx);
    const double subPx = grid.lengthInBeats() * pxPerQuarter;

    if (grid.division != 0 && subPx >= 9.0 && subPx < beatPx * 0.999)
    {
        out.beats = out.subdivisions = true;
        out.lines = edit::gridLines (tempo, grid, t0, t1);
        // a triplet / dotted grid does not contain every beat: add the beats
        if (grid.feel != edit::GridFeel::Straight)
        {
            auto beats = edit::gridLines (tempo, edit::Grid { sig.denominator, edit::GridFeel::Straight }, t0, t1);
            for (auto& l : out.lines) l.isBeat = l.isBar;
            for (const auto& b : beats)
                if (! b.isBar) out.lines.push_back (b);
            std::sort (out.lines.begin(), out.lines.end(), [] (const auto& a, const auto& b) { return a.seconds < b.seconds; });
        }
    }
    else if (beatPx >= 9.0)
    {
        out.beats = true;
        out.lines = edit::gridLines (tempo, edit::Grid { sig.denominator, edit::GridFeel::Straight }, t0, t1);
    }
    else
    {
        while (barPx * double (out.barStep) < 12.0 && out.barStep < 4096) out.barStep *= 2;
        auto bars = edit::gridLines (tempo, edit::Grid { 0, edit::GridFeel::Straight }, t0, t1);
        for (const auto& l : bars)
            if (l.bar % out.barStep == 0) out.lines.push_back (l);
    }
    return out;
}

double barPixels (const AppContext& ctx, double widthPixels)
{
    const auto& tempo = ctx.session.document().tempo;
    const double centre = std::max (0.0, ctx.view.timeForX (widthPixels * 0.5));
    const auto sig = edit::signatureAtBar (tempo, edit::barAtBeat (tempo, tempo.beatAtSeconds (centre)));
    return edit::barLengthInBeats (sig) * secondsPerQuarterAtCentre (ctx, widthPixels) * ctx.view.pixelsPerSecond;
}

double beatPixels (const AppContext& ctx, double widthPixels)
{
    const auto& tempo = ctx.session.document().tempo;
    const double centre = std::max (0.0, ctx.view.timeForX (widthPixels * 0.5));
    const auto sig = edit::signatureAtBar (tempo, edit::barAtBeat (tempo, tempo.beatAtSeconds (centre)));
    return 4.0 / double (std::max (1, sig.denominator)) * secondsPerQuarterAtCentre (ctx, widthPixels) * ctx.view.pixelsPerSecond;
}

double documentEnd (const AppContext& ctx) { return std::max (4.0, ctx.session.document().endTime()); }

void constrainView (AppContext& ctx, double canvasWidth, double canvasHeight)
{
    auto& v = ctx.view;
    v.pixelsPerSecond = juce::jlimit (4.0, 4000.0, v.pixelsPerSecond);
    v.pixelsPerSemitone = juce::jlimit (6.0, 120.0, v.pixelsPerSemitone);
    const double lead = 48.0 / v.pixelsPerSecond; // room before the project start
    const double visible = std::max (1.0, canvasWidth) / v.pixelsPerSecond;
    const double maxStart = std::max (-lead, documentEnd (ctx) - visible * 0.25);
    v.viewStart = juce::jlimit (-lead, maxStart, v.viewStart);
    const double rows = std::max (1.0, canvasHeight) / v.pixelsPerSemitone;
    const double lowest = 11.5, highest = 132.5;
    v.viewTopPitch = rows >= highest - lowest ? highest : juce::jlimit (lowest + rows, highest, v.viewTopPitch);
}

std::vector<float> displayPitches (const Track& t)
{
    std::vector<float> out (t.notes.size(), 60.0f);
    const auto n = (int) t.notes.size();
    // nearest pitched neighbour in time: the previous one wins when both are equally near
    std::vector<int> prev (t.notes.size(), -1);
    int last = -1;
    for (int i = 0; i < n; ++i)
    {
        if (t.notes[(std::size_t) i].kind == NoteKind::Pitched) last = i;
        prev[(std::size_t) i] = last;
    }
    int next = -1;
    for (int i = n - 1; i >= 0; --i)
    {
        const auto& note = t.notes[(std::size_t) i];
        if (note.kind == NoteKind::Pitched)
        {
            next = i;
            out[(std::size_t) i] = note.pitch();
            continue;
        }
        const int p = prev[(std::size_t) i];
        if (p < 0 && next < 0) continue;
        if (p < 0) { out[(std::size_t) i] = t.notes[(std::size_t) next].pitch(); continue; }
        if (next < 0) { out[(std::size_t) i] = t.notes[(std::size_t) p].pitch(); continue; }
        const double dPrev = note.start - t.notes[(std::size_t) p].end, dNext = t.notes[(std::size_t) next].start - note.end;
        out[(std::size_t) i] = (dNext < dPrev ? t.notes[(std::size_t) next] : t.notes[(std::size_t) p]).pitch();
    }
    return out;
}

juce::String toolName (Tool t)
{
    switch (t)
    {
        case Tool::Main: return "Main";
        case Tool::Pitch: return "Pitch";
        case Tool::PitchModulation: return "Pitch Modulation";
        case Tool::PitchDrift: return "Pitch Drift";
        case Tool::Formant: return "Formants";
        case Tool::Amplitude: return "Amplitude";
        case Tool::Fade: return "Fades";
        case Tool::Timing: return "Timing";
        case Tool::TimeHandle: return "Time Handles";
        case Tool::AttackSpeed: return "Attack Speed";
        case Tool::Separation: return "Note Separation";
        case Tool::Scroll: return "Scroll";
        case Tool::Zoom: return "Zoom";
    }
    return {};
}

juce::String prettyAccidentals (const std::string& s)
{
    juce::String out;
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        const char c = s[i];
        if (i > 0 && c == '#') out << juce::String::charToString ((juce::juce_wchar) 0x266f);
        else if (i > 0 && c == 'b' && (s[i - 1] >= 'A' && s[i - 1] <= 'G')) out << juce::String::charToString ((juce::juce_wchar) 0x266d);
        else out << juce::String::charToString ((juce::juce_wchar) (unsigned char) c);
    }
    return out;
}

juce::String pitchReadout (const Document& doc, double midi)
{
    const auto r = edit::describePitch (midi, doc.scale, doc.tuning);
    const int cents = juce::roundToInt (r.cents);
    return prettyAccidentals (r.name) + "  " + (cents >= 0 ? "+" : "-") + juce::String (std::abs (cents)) + " ct";
}
} // namespace vm::ui::noteeditor
