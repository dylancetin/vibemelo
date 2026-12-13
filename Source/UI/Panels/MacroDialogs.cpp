// The four macro dialogs: correct pitch, quantize time, leveling, sibilant balance.
#include "Dialogs.h"
#include "PreviewPanel.h"

namespace vm::ui
{
using namespace panels;

MacroScope MacroScope::from (const AppContext& ctx)
{
    MacroScope s;
    const auto& doc = ctx.session.document();
    const auto& selection = ctx.session.selection();
    const auto count = [&s] (const Track& t, const Note& n)
    {
        s.ids.push_back (n.id);
        if (std::find (s.tracks.begin(), s.tracks.end(), t.id) == s.tracks.end()) s.tracks.push_back (t.id);
        ++s.notes;
        if (n.kind == NoteKind::Pitched) ++s.pitched;
        if (n.kind == NoteKind::Sibilant) ++s.sibilant;
        if (n.kind == NoteKind::Pitched && n.pitchEditedByHand) ++s.tunedByHand;
    };
    if (! selection.empty())
    {
        for (const auto& t : doc.tracks)
            for (const auto& n : t.notes)
                if (selection.count (n.id) != 0) count (t, n);
        if (s.notes > 0)
        {
            s.description = s.notes == 1 ? juce::String ("Applies to the selected note") : "Applies to the " + juce::String (s.notes) + " selected notes";
            if (s.tracks.size() > 1) s.description << " on " << int (s.tracks.size()) << " tracks";
            return s;
        }
    }
    if (const auto* t = ctx.activeTrack())
    {
        for (const auto& n : t->notes) count (*t, n);
        if (s.notes > 0)
        {
            s.description = "Nothing selected: applies to all " + juce::String (s.notes) + " notes of " + juce::String (t->name).quoted();
            return s;
        }
    }
    s.description = "There are no notes to work on";
    return s;
}

namespace
{
/** Shared layout of the macro dialogs: a line saying what is affected, then a form. */
class MacroPanel : public PreviewPanel
{
public:
    MacroPanel (AppContext& c, const juce::String& title, const juce::String& undoName)
        : PreviewPanel (c, title, undoName), scope (MacroScope::from (c))
    {
        addAndMakeVisible (scopeLine);
        addAndMakeVisible (form);
        form.labelWidth = 118;
        form.padX = 16;
        form.rowGap = 8;
        scopeLine.setText (scope.description, scope.usable() ? theme::textDim : theme::warn);
    }

protected:
    void ready (int width = 420)
    {
        form.setEnabled (scope.usable());
        okButton.setEnabled (scope.usable());
        setContentSize (width, 34 + form.preferredHeight());
    }
    void layoutContent (juce::Rectangle<int> area) override
    {
        scopeLine.setBounds (area.removeFromTop (34).reduced (16, 0).withTrimmedTop (8));
        form.setBounds (area);
    }

    MacroScope scope;
    TextLine scopeLine;
    Form form;
};

// ---- correct pitch ---------------------------------------------------------------------------------------

class CorrectPitchPanel final : public MacroPanel
{
public:
    explicit CorrectPitchPanel (AppContext& c) : MacroPanel (c, "Correct Pitch", "Correct Pitch")
    {
        configurePercentSlider (centre, 0.0, 100.0, 0.0);
        configurePercentSlider (drift, 0.0, 100.0, 0.0);
        const auto key = juce::String (edit::keyName (session.document().scale));
        const bool chords = ! session.document().chords.empty();
        snap.addItem ("Semitones", 1);
        snap.addItem ("Scale: " + key, 2);
        snap.addItem (chords ? "Chord tones" : "Chord tones (no chords yet: scale)", 3);
        snap.addItem (chords ? "Chord scale" : "Chord scale (no chords yet: scale)", 4);
        snap.setSelectedId (session.snap().pitchSnap == vm::PitchSnap::Scale ? 2 : 1, juce::dontSendNotification);
        includeHand.setButtonText (scope.tunedByHand == 0 ? juce::String ("No notes were tuned by hand")
                                   : scope.tunedByHand == 1 ? juce::String ("Include the note tuned by hand")
                                                            : "Include the " + juce::String (scope.tunedByHand) + " notes tuned by hand");
        includeHand.setEnabled (scope.tunedByHand > 0);

        form.addRow ("Pitch centre", { &centre });
        form.addRow ("Pitch drift", { &drift });
        form.addRow ("Snap to", { &snap });
        form.addRow ({}, { &includeHand });

        centre.onValueChange = drift.onValueChange = [this] { settingsChanged(); };
        snap.onChange = includeHand.onClick = [this] { if (isPreviewing()) settingsChanged(); };
        setFooterText (scope.pitched == scope.notes ? juce::String() : juce::String (scope.pitched) + " of " + juce::String (scope.notes) + " are pitched");
        ready();
    }
    juce::String kind() const override { return "correctPitch"; }

private:
    void applySettings (Document& d) override
    {
        edit::CorrectPitchOptions o;
        o.centerPercent = float (centre.getValue());
        o.driftPercent = float (drift.getValue());
        switch (snap.getSelectedId())
        {
            case 2: o.snap = edit::PitchSnap::Scale; break;
            case 3: o.snap = edit::PitchSnap::ChordTones; break;
            case 4: o.snap = edit::PitchSnap::ChordScale; break;
            default: o.snap = edit::PitchSnap::Semitone; break;
        }
        o.includeHandEdited = includeHand.getToggleState();
        scope.forEachTrack (d, [&] (Track& t) { edit::correctPitch (d, t, scope.ids, o); });
    }

    juce::Slider centre, drift;
    juce::ComboBox snap;
    juce::ToggleButton includeHand;
};

// ---- quantize time ---------------------------------------------------------------------------------------

class QuantizePanel final : public MacroPanel
{
public:
    explicit QuantizePanel (AppContext& c) : MacroPanel (c, "Quantize Time", "Quantize Time")
    {
        // The editor's snap grid first, then explicit note values.
        const auto s = session.snap();
        edit::Grid fromSnap;
        bool snapUsable = false;
        if (s.gridBeats > 0.0)
        {
            const double division = 4.0 / s.gridBeats;
            if (division >= 0.99 && std::abs (division - std::round (division)) < 1.0e-6)
            {
                fromSnap.division = int (std::round (division));
                fromSnap.feel = s.gridTriplets ? edit::GridFeel::Triplet : edit::GridFeel::Straight;
                snapUsable = true;
            }
        }
        if (snapUsable)
        {
            grids.push_back (fromSnap);
            grid.addItem ("Editor grid (" + juce::String (edit::gridName (fromSnap)) + ")", 1);
            grid.addSeparator();
        }
        for (const auto feel : { edit::GridFeel::Straight, edit::GridFeel::Triplet })
        {
            for (const int division : { 0, 2, 4, 8, 16, 32 })
            {
                if (division == 0 && feel != edit::GridFeel::Straight) continue;
                const edit::Grid g { division, feel };
                grids.push_back (g);
                juce::String name (edit::gridName (g));
                if (feel == edit::GridFeel::Triplet) name = name.upToLastOccurrenceOf ("T", false, false) + " triplet";
                grid.addItem (name, int (grids.size()));
            }
            if (feel == edit::GridFeel::Straight) grid.addSeparator();
        }
        int initial = 1;
        if (! snapUsable)
            for (std::size_t i = 0; i < grids.size(); ++i)
                if (grids[i] == edit::Grid { 16, edit::GridFeel::Straight }) initial = int (i) + 1;
        grid.setSelectedId (initial, juce::dontSendNotification);
        configurePercentSlider (intensity, 0.0, 100.0, 0.0);

        form.addRow ("Grid", { &grid });
        form.addRow ("Intensity", { &intensity });
        intensity.onValueChange = [this] { settingsChanged(); };
        grid.onChange = [this] { if (isPreviewing()) settingsChanged(); };
        setFooterText ("Note starts move toward the grid");
        ready();
    }
    juce::String kind() const override { return "quantizeTime"; }

private:
    void applySettings (Document& d) override
    {
        edit::QuantizeOptions o;
        const int index = grid.getSelectedId() - 1;
        if (index >= 0 && index < int (grids.size())) o.grid = grids[(std::size_t) index];
        o.percent = float (intensity.getValue());
        scope.forEachTrack (d, [&] (Track& t) { edit::quantizeTime (d.tempo, t, scope.ids, o); });
    }

    std::vector<edit::Grid> grids;
    juce::ComboBox grid;
    juce::Slider intensity;
};

// ---- leveling --------------------------------------------------------------------------------------------

class LevelingPanel final : public MacroPanel
{
public:
    explicit LevelingPanel (AppContext& c) : MacroPanel (c, "Level Notes", "Level Notes")
    {
        configurePercentSlider (quietUp, 0.0, 100.0, 0.0);
        configurePercentSlider (loudDown, 0.0, 100.0, 0.0);
        form.addRow ("Quiet notes louder", { &quietUp });
        form.addRow ("Loud notes quieter", { &loudDown });
        quietUp.onValueChange = loudDown.onValueChange = [this] { settingsChanged(); };

        double sum = 0.0;
        int n = 0;
        for (const auto id : scope.tracks)
            if (const auto* t = session.document().findTrack (id))
            {
                double level = 0.0;
                if (edit::typicalLevelDb (*t, scope.ids, level))
                {
                    sum += level;
                    ++n;
                }
            }
        if (n > 0) setFooterText ("Typical level " + text::number (sum / n, 1) + " dB");
        ready();
    }
    juce::String kind() const override { return "leveling"; }

private:
    void applySettings (Document& d) override
    {
        edit::LevelingOptions o;
        o.quietUpPercent = float (quietUp.getValue());
        o.loudDownPercent = float (loudDown.getValue());
        scope.forEachTrack (d, [&] (Track& t) { edit::levelNotes (t, scope.ids, o); });
    }

    juce::Slider quietUp, loudDown;
};

// ---- sibilant balance ------------------------------------------------------------------------------------

class SibilantPanel final : public MacroPanel
{
public:
    explicit SibilantPanel (AppContext& c) : MacroPanel (c, "Sibilant Balance", "Sibilant Balance")
    {
        configurePercentSlider (amount, -100.0, 100.0, 0.0);
        form.addRow ("Sibilant level", { &amount });
        form.addWide (&hint);
        hint.fontSize = 12.0f;
        hint.setText (juce::String::fromUTF8 ("\xe2\x88\x92" "100 % silences them, 0 % is as recorded, +100 % is +12 dB"), theme::textFaint);
        amount.onValueChange = [this] { settingsChanged(); };
        if (scope.usable() && scope.sibilant == 0)
        {
            scopeLine.setText ("No sibilant notes among " + juce::String (scope.notes == 1 ? "the note" : "these " + juce::String (scope.notes) + " notes"), theme::warn);
            scope.notes = 0; // nothing to do
        }
        else if (scope.usable())
            setFooterText (juce::String (scope.sibilant) + (scope.sibilant == 1 ? " sibilant note" : " sibilant notes"));
        ready();
    }
    juce::String kind() const override { return "sibilantBalance"; }

private:
    void applySettings (Document& d) override
    {
        const float a = float (amount.getValue() / 100.0);
        scope.forEachTrack (d, [&] (Track& t) { edit::setSibilantBalance (t, scope.ids, a); });
    }

    juce::Slider amount;
    TextLine hint;
};

template <typename Panel>
void openPanel (AppContext& ctx, juce::Component* anchor, const char* kind)
{
    if (auto* open = findDialog (ctx, kind))
    {
        open->toFront (true);
        return;
    }
    showDialog (ctx, std::make_unique<Panel> (ctx), anchor);
}
} // namespace

void showCorrectPitchDialog (AppContext& ctx, juce::Component* anchor) { openPanel<CorrectPitchPanel> (ctx, anchor, "correctPitch"); }
void showQuantizeTimeDialog (AppContext& ctx, juce::Component* anchor) { openPanel<QuantizePanel> (ctx, anchor, "quantizeTime"); }
void showLevelingDialog (AppContext& ctx, juce::Component* anchor) { openPanel<LevelingPanel> (ctx, anchor, "leveling"); }
void showSibilantBalanceDialog (AppContext& ctx, juce::Component* anchor) { openPanel<SibilantPanel> (ctx, anchor, "sibilantBalance"); }
} // namespace vm::ui
