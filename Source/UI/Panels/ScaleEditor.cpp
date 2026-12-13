// Scale editor: key and scale, the scale's degrees as a twelve-step strip, detected key, tuning system and
// reference pitch. Every change is applied at once as its own undo step (ContextOps.h).
#include "Dialogs.h"
#include "DialogPanel.h"
#include "PanelState.h"
#include "Core/Analysis/Analysis.h"

namespace vm::ui
{
using namespace panels;

namespace
{
const juce::String dot = juce::String::fromUTF8 (" \xc2\xb7 ");

/** Twelve equal columns; shared by the degree strip and the read-outs below it so that they line up. */
juce::Rectangle<float> cellBounds (juce::Rectangle<int> area, int index)
{
    const float w = float (area.getWidth()) / 12.0f;
    return { float (area.getX()) + w * float (index), float (area.getY()), w, float (area.getHeight()) };
}

/** The twelve semitone steps above the tonic. Steps that are scale degrees are lit; clicking toggles a step,
    dragging a lit step up or down fine-tunes it in cents. */
class DegreeStrip : public juce::Component, public juce::SettableTooltipClient
{
public:
    struct Cell
    {
        juce::String name;
        bool active = false;
        int degreeIndex = -1; // index in Scale::degreeCents
        float cents = 0.0f;   // of the degree, above the tonic
    };
    std::array<Cell, 12> cells;

    std::function<void (int step)> onToggle;
    std::function<void (int step)> onDragBegin;
    std::function<void (int step, float cents)> onDrag;
    std::function<void()> onDragEnd;
    std::function<void (int step)> onReset;

    void paint (juce::Graphics& g) override
    {
        for (int i = 0; i < 12; ++i)
        {
            const auto& c = cells[(std::size_t) i];
            const auto r = cellBounds (getLocalBounds(), i).reduced (1.5f, 0.0f);
            const bool hot = i == hover || i == dragStep;
            g.setColour (c.active ? (hot ? theme::accentDeep.brighter (0.15f) : theme::accentDeep) : (hot ? theme::controlHover : theme::control));
            g.fillRoundedRectangle (r, 4.0f);
            if (i == 0)
            {
                g.setColour (theme::accent);
                g.drawRoundedRectangle (r.reduced (0.75f), 4.0f, 1.5f);
            }
            g.setColour (c.active ? theme::text : theme::textFaint);
            g.setFont (theme::font (13.0f, c.active));
            g.drawText (c.name, r.withTrimmedBottom (r.getHeight() * 0.42f), juce::Justification::centredBottom, false);
            const float off = c.cents - float (i) * 100.0f;
            g.setFont (theme::font (10.5f));
            g.setColour (c.active ? theme::text.withAlpha (0.75f) : theme::textFaint);
            const auto lower = r.withTrimmedTop (r.getHeight() * 0.58f);
            if (c.active && std::abs (off) >= 0.05f) g.drawText (text::signedNumber (off, 1), lower, juce::Justification::centredTop, false);
            else if (i == 0) g.drawText ("tonic", lower, juce::Justification::centredTop, false);
        }
    }

    int stepAt (juce::Point<float> p) const { return juce::jlimit (0, 11, int (p.x / (float (getWidth()) / 12.0f))); }

    void mouseMove (const juce::MouseEvent& e) override { setHover (stepAt (e.position)); }
    void mouseExit (const juce::MouseEvent&) override { setHover (-1); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        pressStep = stepAt (e.position);
        dragStep = -1;
        if ((e.mods.isAltDown() || e.mods.isCommandDown()) && pressStep > 0 && cells[(std::size_t) pressStep].active)
        {
            if (onReset) onReset (pressStep);
            pressStep = -1;
        }
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (pressStep <= 0 || ! cells[(std::size_t) pressStep].active) return;
        if (dragStep < 0)
        {
            if (std::abs (e.getDistanceFromDragStartY()) < 4) return;
            dragStep = pressStep;
            dragBase = cells[(std::size_t) pressStep].cents;
            if (onDragBegin) onDragBegin (dragStep);
        }
        const float perPixel = e.mods.isShiftDown() ? 0.1f : 0.5f;
        if (onDrag) onDrag (dragStep, dragBase - float (e.getDistanceFromDragStartY()) * perPixel);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (dragStep >= 0)
        {
            dragStep = -1;
            if (onDragEnd) onDragEnd();
        }
        else if (pressStep > 0 && e.mouseWasClicked() && onToggle) onToggle (pressStep);
        pressStep = -1;
        repaint();
    }

private:
    void setHover (int h)
    {
        if (h == hover) return;
        hover = h;
        repaint();
    }
    int hover = -1, pressStep = -1, dragStep = -1;
    float dragBase = 0.0f;
};

/** A line of twelve small texts under the degree strip. */
class CellLine : public juce::Component
{
public:
    std::array<juce::String, 12> texts;
    std::array<bool, 12> bright {};
    void paint (juce::Graphics& g) override
    {
        g.setFont (theme::font (11.0f));
        for (int i = 0; i < 12; ++i)
        {
            g.setColour (bright[(std::size_t) i] ? theme::text : theme::textFaint);
            g.drawText (texts[(std::size_t) i], cellBounds (getLocalBounds(), i), juce::Justification::centred, false);
        }
    }
};

class ScaleEditorPanel final : public DialogPanel
{
public:
    explicit ScaleEditorPanel (AppContext& c) : DialogPanel (c, "Key, Scale and Tuning")
    {
        addAndMakeVisible (form);
        form.labelWidth = 92;
        form.padX = 16;
        form.rowGap = 7;

        for (const auto& p : edit::scalePresets()) preset.addItem (juce::String (p.name), preset.getNumItems() + 1);
        tonic.onChange = [this]
        {
            const int wanted = tonic.getSelectedId() - 1;
            if (wanted < 0) return;
            session.perform ("Set Key", [&] (Document& d)
            {
                edit::transposeKey (d, wanted - d.scale.tonic);
                return RenderRanges {};
            });
        };
        preset.onChange = [this]
        {
            const int index = preset.getSelectedId() - 1;
            const auto& presets = edit::scalePresets();
            if (index < 0 || index >= int (presets.size())) return;
            session.perform ("Set Scale", [&] (Document& d)
            {
                edit::setKey (d, d.scale.tonic, presets[(std::size_t) index].name);
                return RenderRanges {};
            });
        };

        strip.setTooltip ("Click a step to add it to the scale or remove it. Drag a lit step up or down to fine-tune it in cents (Shift: finer); Alt-click puts it back.");
        strip.onToggle = [this] (int step)
        {
            const auto cell = strip.cells[(std::size_t) step];
            session.perform (cell.active ? "Remove Scale Degree" : "Add Scale Degree", [&] (Document& d)
            {
                if (cell.active) edit::removeScaleDegree (d, cell.degreeIndex);
                else edit::addScaleDegree (d, float (step) * 100.0f);
                return RenderRanges {};
            });
        };
        strip.onDragBegin = [this] (int step)
        {
            dragDegree = strip.cells[(std::size_t) step].degreeIndex;
            session.beginGesture ("Tune Scale Degree");
        };
        strip.onDrag = [this] (int step, float cents)
        {
            // Stay within the step's own semitone so that it remains the same step of the strip.
            const float limited = juce::jlimit (float (step) * 100.0f - 49.0f, float (step) * 100.0f + 49.0f, cents);
            session.updateGesture ([&] (Document& d)
            {
                edit::setScaleDegree (d, dragDegree, limited);
                return RenderRanges {};
            });
        };
        strip.onDragEnd = [this] { session.endGesture(); };
        strip.onReset = [this] (int step)
        {
            const int index = strip.cells[(std::size_t) step].degreeIndex;
            session.perform ("Tune Scale Degree", [&] (Document& d)
            {
                edit::setScaleDegree (d, index, float (step) * 100.0f);
                return RenderRanges {};
            });
        };

        useDetected.setButtonText ("Use key");
        useDetected.onClick = [this]
        {
            if (! haveEstimate) return;
            session.perform ("Set Key", [&] (Document& d)
            {
                edit::setScale (d, estimate.scale);
                return RenderRanges {};
            });
        };
        matchTuning.setButtonText ("Match pitch");
        matchTuning.setTooltip ("Sets the reference pitch to where the notes actually sit");
        matchTuning.onClick = [this]
        {
            if (! haveEstimate) return;
            const double hz = 440.0 * std::pow (2.0, double (estimate.tuningOffsetCents) / 1200.0);
            session.perform ("Reference Pitch", [&] (Document& d)
            {
                edit::setReferencePitch (d, hz);
                return RenderRanges {};
            });
        };

        for (const auto& p : edit::tuningPresets()) tuning.addItem (juce::String (p.name), tuning.getNumItems() + 1);
        for (int pc = 0; pc < 12; ++pc) root.addItem ("on " + juce::String (edit::pitchClassName (pc, edit::Accidentals::Sharps)), pc + 1);
        root.setTooltip ("The note the tuning system's intervals are built on");
        const auto applyTuning = [this]
        {
            const int index = tuning.getSelectedId() - 1;
            const auto& presets = edit::tuningPresets();
            if (index < 0 || index >= int (presets.size())) return;
            const int rootPc = juce::jmax (0, root.getSelectedId() - 1);
            session.uiState().setProperty ("tuningRoot", rootPc, nullptr);
            session.perform ("Set Tuning", [&] (Document& d)
            {
                edit::setTuningPreset (d, presets[(std::size_t) index].name, rootPc);
                return RenderRanges {};
            });
        };
        tuning.onChange = applyTuning;
        root.onChange = applyTuning;
        root.setSelectedId (juce::jlimit (0, 11, int (session.uiState().getProperty ("tuningRoot", 0))) + 1, juce::dontSendNotification);

        reference.format = [] (double hz) { return text::number (hz, 1) + " Hz"; };
        reference.unitsPerPixel = 0.1;
        reference.setTooltip ("Frequency of A4, 220 to 880 Hz. Drag, click to type, Alt-click for 440 Hz.");
        const auto setReference = [this] (double hz)
        {
            session.perform ("Reference Pitch", [&] (Document& d)
            {
                edit::setReferencePitch (d, hz);
                return RenderRanges {};
            });
        };
        reference.onCommit = setReference;
        reference.onReset = [setReference] { setReference (440.0); };
        reference.onDragBegin = [this]
        {
            referenceBase = session.document().tuning.referenceHz;
            session.beginGesture ("Reference Pitch");
        };
        reference.onDrag = [this] (double delta)
        {
            session.updateGesture ([&] (Document& d)
            {
                edit::setReferencePitch (d, referenceBase + delta);
                return RenderRanges {};
            });
        };
        reference.onDragEnd = [this] { session.endGesture(); };
        referenceHint.fontSize = 12.0f;

        detected.fontSize = 12.5f;
        form.addRow ("Key", { &tonic, &preset }, { 0.28f, 1.0f });
        form.addRow ("Degrees", { &strip }, {}, 46);
        form.addRow ("Cents", { &centsLine }, {}, 14);
        form.addRow ("Frequency", { &hzLine }, {}, 14);
        form.addSpace (4);
        form.addRow ("Detected", { &detected, &useDetected, &matchTuning }, { 1.0f, 0.3f, 0.36f });
        form.addSpace (4);
        form.addRow ("Tuning", { &tuning, &root }, { 1.0f, 0.4f });
        form.addRow ("Reference", { &reference, &referenceHint }, { 0.4f, 1.0f });

        setButtons ("Done", {});
        setFooterText ("Changes apply at once and can be undone");
        setContentSize (620, form.preferredHeight());
        detect();
        refresh();
    }
    juce::String kind() const override { return "scaleEditor"; }

private:
    void layoutContent (juce::Rectangle<int> area) override { form.setBounds (area); }

    void documentUpdated (const DocumentChange& change) override
    {
        if (change.kind != DocumentChange::Kind::Gesture && (! change.ranges.empty() || change.trackListChanged || change.trackPropertiesChanged)) detect();
        refresh();
    }

    void detect()
    {
        const auto& doc = session.document();
        std::vector<const Track*> tracks;
        for (const auto& t : doc.tracks)
            if (! t.notes.empty() && edit::isTrackAudible (doc, t.id)) tracks.push_back (&t);
        haveEstimate = ! tracks.empty();
        if (haveEstimate) estimate = detectKey (tracks);
    }

    void refresh()
    {
        const auto& doc = session.document();
        const auto& scale = doc.scale;
        const auto names = edit::pitchClassNames (scale);

        tonic.clear (juce::dontSendNotification);
        for (int pc = 0; pc < 12; ++pc) tonic.addItem (juce::String (names[(std::size_t) pc]), pc + 1);
        tonic.setSelectedId (scale.tonic + 1, juce::dontSendNotification);

        int presetId = 0;
        const auto& presets = edit::scalePresets();
        for (std::size_t i = 0; i < presets.size(); ++i)
            if (presets[i].name == scale.name) presetId = int (i) + 1;
        preset.setTextWhenNothingSelected (juce::String (scale.name));
        preset.setSelectedId (presetId, juce::dontSendNotification);

        // strip: which of the twelve steps are degrees
        for (int i = 0; i < 12; ++i)
        {
            auto& cell = strip.cells[(std::size_t) i];
            cell.name = juce::String (names[(std::size_t) ((scale.tonic + i) % 12)]);
            cell.active = false;
            cell.degreeIndex = -1;
            cell.cents = float (i) * 100.0f;
        }
        for (std::size_t d = 0; d < scale.degreeCents.size(); ++d)
        {
            const int step = juce::jlimit (0, 11, juce::roundToInt (scale.degreeCents[d] / 100.0f) % 12);
            auto& cell = strip.cells[(std::size_t) step];
            if (cell.active) continue;
            cell.active = true;
            cell.degreeIndex = int (d);
            cell.cents = scale.degreeCents[d];
        }
        strip.repaint();

        // read-out: where each step really sounds in this tuning (cents above the tonic, frequency around C4)
        const edit::MusicContext mc (doc);
        const double shift = edit::referenceShift (doc.tuning);
        const auto fill = [&] (const std::vector<double>& targets, bool bright, double tonicTarget)
        {
            for (const double target : targets)
            {
                double above = std::fmod (target - tonicTarget + 24.0, 12.0);
                if (above > 11.5) above -= 12.0;
                const int step = juce::jlimit (0, 11, juce::roundToInt (above));
                if (bright && ! strip.cells[(std::size_t) step].active) continue;
                if (! bright && strip.cells[(std::size_t) step].active) continue;
                centsLine.texts[(std::size_t) step] = text::number (above * 100.0, 1);
                double midi = 60.0 + target + shift;
                if (target < tonicTarget - 0.5) midi += 12.0; // keep the octave ascending from the tonic
                hzLine.texts[(std::size_t) step] = text::number (midiToHz (midi), 1);
                centsLine.bright[(std::size_t) step] = hzLine.bright[(std::size_t) step] = bright;
            }
        };
        const auto chromatic = edit::snapTargets (mc, edit::PitchSnap::Semitone);
        const auto inScale = edit::snapTargets (mc, edit::PitchSnap::Scale);
        double tonicTarget = double (scale.tonic);
        double best = 1.0e9;
        for (const double t : chromatic)
        {
            double d = std::abs (t - double (scale.tonic));
            d = juce::jmin (d, 12.0 - d);
            if (d < best)
            {
                best = d;
                tonicTarget = t;
            }
        }
        for (auto& s : centsLine.texts) s.clear();
        for (auto& s : hzLine.texts) s.clear();
        fill (chromatic, false, tonicTarget);
        fill (inScale, true, tonicTarget);
        centsLine.repaint();
        hzLine.repaint();

        // detected key
        if (! haveEstimate)
        {
            detected.setText ("No audible notes to analyse", theme::textFaint);
            useDetected.setEnabled (false);
            matchTuning.setEnabled (false);
        }
        else
        {
            const bool same = estimate.scale.tonic == scale.tonic && estimate.scale.degreeCents == scale.degreeCents;
            juce::String s = juce::String (edit::keyName (estimate.scale)) + dot + juce::String (juce::roundToInt (estimate.confidence * 100.0f)) + " % sure";
            const double offset = double (estimate.tuningOffsetCents);
            if (std::abs (offset) >= 1.0) s << dot << "notes sit " << text::signedNumber (offset, 0) << " ct";
            detected.setText (s, same ? theme::ok : theme::text);
            useDetected.setEnabled (! same);
            const double wantedHz = 440.0 * std::pow (2.0, offset / 1200.0);
            matchTuning.setEnabled (std::abs (offset) >= 3.0 && std::abs (wantedHz - doc.tuning.referenceHz) > 0.05);
        }

        // tuning
        int tuningId = 0;
        const auto& tunings = edit::tuningPresets();
        for (std::size_t i = 0; i < tunings.size(); ++i)
            if (tunings[i].name == doc.tuning.name) tuningId = int (i) + 1;
        tuning.setTextWhenNothingSelected (juce::String (doc.tuning.name));
        tuning.setSelectedId (tuningId, juce::dontSendNotification);
        root.setEnabled (tuningId > 1);
        if (! reference.isBeingEdited()) reference.setValue (doc.tuning.referenceHz);
        const double cents = 1200.0 * std::log2 (doc.tuning.referenceHz / 440.0);
        referenceHint.setText (std::abs (cents) < 0.05 ? juce::String ("A4, concert pitch") : "A4, " + text::signedNumber (cents, 1) + " ct from 440 Hz", theme::textDim);
    }

    Form form;
    juce::ComboBox tonic, preset, tuning, root;
    DegreeStrip strip;
    CellLine centsLine, hzLine;
    TextLine detected, referenceHint;
    juce::TextButton useDetected, matchTuning;
    ValueField reference;

    KeyEstimate estimate;
    bool haveEstimate = false;
    int dragDegree = -1;
    double referenceBase = 440.0;
};
} // namespace

void showScaleEditor (AppContext& ctx, juce::Component* anchor)
{
    if (auto* open = findDialog (ctx, "scaleEditor"))
    {
        open->toFront (true);
        return;
    }
    showDialog (ctx, std::make_unique<ScaleEditorPanel> (ctx), anchor);
}
} // namespace vm::ui
