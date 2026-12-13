// Tempo dialog: one constant tempo and the time signature, with tap tempo, tempo detection from the active
// track, halve / double, and the choice of what happens to the notes. Live preview like the macro dialogs.
#include "Dialogs.h"
#include "PanelState.h"
#include "PreviewPanel.h"
#include "Core/Analysis/Analysis.h"
#include <thread>

namespace vm::ui
{
using namespace panels;

namespace
{
const juce::String dot = juce::String::fromUTF8 (" \xc2\xb7 ");

class TempoPanel final : public PreviewPanel
{
public:
    explicit TempoPanel (AppContext& c) : PreviewPanel (c, "Tempo and Time Signature", "Set Tempo")
    {
        const auto& map = session.document().tempo;
        bpm = map.tempos.front().bpm;
        numerator = map.signatures.front().numerator;
        denominator = map.signatures.front().denominator;
        timing = noteTimingPreference (session);

        addAndMakeVisible (form);
        form.labelWidth = 104;
        form.padX = 16;
        form.rowGap = 8;

        tempo.format = [] (double v) { return text::number (v, 2) + " bpm"; };
        tempo.unitsPerPixel = 0.1;
        tempo.setTooltip ("Drag or click to type. Shift-drag for fine steps.");
        tempo.onCommit = [this] (double v) { setBpm (v); };
        tempo.onDragBegin = [this] { dragBase = bpm; };
        tempo.onDrag = [this] (double delta) { setBpm (dragBase + delta); };
        halve.setButtonText (juce::String::fromUTF8 ("\xc3\xb7 2"));
        twice.setButtonText (juce::String::fromUTF8 ("\xc3\x97 2"));
        halve.setTooltip ("Half tempo: every beat becomes two");
        twice.setTooltip ("Double tempo");
        halve.onClick = [this] { setBpm (bpm * 0.5); };
        twice.onClick = [this] { setBpm (bpm * 2.0); };

        tap.setButtonText ("Tap");
        tap.setTooltip ("Click in time with the music; the tempo follows from the second tap on");
        tap.onClick = [this] { tapped(); };
        tapInfo.setText ("Tap along to set the tempo", theme::textFaint);

        detect.setButtonText ("Detect");
        detect.onClick = [this] { startDetection(); };
        useDetected.setButtonText ("Use");
        useDetected.setEnabled (false);
        useDetected.onClick = [this] { if (haveEstimate) setBpm (estimate.bpm); };
        const auto* track = session.activeTrack();
        const bool canDetect = track != nullptr && track->audio != nullptr && track->audio->numFrames() > 0;
        detect.setEnabled (canDetect);
        detectInfo.setText (canDetect ? "From the audio of " + juce::String (track->name).quoted() : juce::String ("No active track with audio"), theme::textFaint);

        for (int n = 1; n <= 16; ++n) numeratorBox.addItem (juce::String (n), n);
        for (const int d : { 1, 2, 4, 8, 16, 32 }) denominatorBox.addItem (juce::String (d), d);
        numeratorBox.setSelectedId (numerator, juce::dontSendNotification);
        if (numeratorBox.getSelectedId() == 0) numeratorBox.setText (juce::String (numerator), juce::dontSendNotification);
        denominatorBox.setSelectedId (denominator, juce::dontSendNotification);
        const auto signatureChanged = [this]
        {
            if (numeratorBox.getSelectedId() > 0) numerator = numeratorBox.getSelectedId();
            if (denominatorBox.getSelectedId() > 0) denominator = denominatorBox.getSelectedId();
            signatureTouched = true;
            settingsChanged();
        };
        numeratorBox.onChange = signatureChanged;
        denominatorBox.onChange = signatureChanged;
        slash.setText ("/", theme::textDim);
        slash.justification = juce::Justification::centred;
        const int extraSignatures = int (map.signatures.size()) - 1;
        signatureInfo.setText (extraSignatures > 0 ? "from bar 1; " + juce::String (extraSignatures) + (extraSignatures == 1 ? " later change stays" : " later changes stay")
                                                   : juce::String ("for the whole project"),
                               theme::textFaint);

        keepSeconds.setButtonText ("Keep their time: the grid moves under the audio");
        keepMusical.setButtonText ("Keep their bar position: notes are re-timed");
        keepSeconds.setRadioGroupId (1);
        keepMusical.setRadioGroupId (1);
        keepSeconds.setClickingTogglesState (true);
        keepMusical.setClickingTogglesState (true);
        (timing == edit::NoteTiming::KeepMusicalPosition ? keepMusical : keepSeconds).setToggleState (true, juce::dontSendNotification);
        const auto timingChanged = [this]
        {
            const auto wanted = keepMusical.getToggleState() ? edit::NoteTiming::KeepMusicalPosition : edit::NoteTiming::KeepSeconds;
            if (wanted == timing) return;
            timing = wanted;
            setNoteTimingPreference (session, timing);
            if (tempoTouched) settingsChanged();
        };
        keepSeconds.onClick = timingChanged;
        keepMusical.onClick = timingChanged;

        form.addRow ("Tempo", { &tempo, &halve, &twice }, { 1.0f, 0.36f, 0.36f });
        form.addRow ("Tap tempo", { &tap, &tapInfo }, { 0.3f, 1.0f });
        form.addRow ("From audio", { &detect, &detectInfo, &useDetected }, { 0.3f, 0.76f, 0.24f });
        form.addSpace (4);
        form.addRow ("Time signature", { &numeratorBox, &slash, &denominatorBox, &signatureInfo }, { 0.26f, 0.06f, 0.26f, 0.8f });
        form.addSpace (4);
        form.addRow ("Notes", { &keepSeconds });
        form.addRow ({}, { &keepMusical });

        const int changes = int (map.tempos.size()) - 1;
        if (changes > 0)
            setFooterText (juce::String (changes) + (changes == 1 ? " tempo change is" : " tempo changes are") + " replaced when you set a tempo", theme::warn);
        tempo.setValue (bpm);
        setContentSize (470, form.preferredHeight());
    }
    juce::String kind() const override { return "tempo"; }

private:
    void layoutContent (juce::Rectangle<int> area) override { form.setBounds (area); }

    void applySettings (Document& d) override
    {
        if (tempoTouched) edit::setConstantTempo (d, bpm, timing);
        if (signatureTouched) edit::setTimeSignature (d, 0, numerator, denominator);
    }

    void setBpm (double v)
    {
        if (! std::isfinite (v)) return;
        bpm = juce::jlimit (edit::kMinBpm, edit::kMaxBpm, v);
        tempo.setValue (bpm);
        tempoTouched = true;
        settingsChanged();
    }

    void tapped()
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (! taps.empty() && now - taps.back() > 2500.0) taps.clear();
        taps.push_back (now);
        if (taps.size() > 9) taps.erase (taps.begin());
        if (taps.size() < 2)
        {
            tapInfo.setText ("Keep tapping", theme::textDim);
            return;
        }
        const double interval = (taps.back() - taps.front()) / double (taps.size() - 1);
        if (interval <= 0.0) return;
        setBpm (60000.0 / interval);
        tapInfo.setText (juce::String (int (taps.size())) + " taps" + dot + text::number (bpm, 1) + " bpm", theme::text);
    }

    void startDetection()
    {
        const auto* track = session.activeTrack();
        if (detecting || track == nullptr || track->audio == nullptr) return;
        detecting = true;
        detect.setEnabled (false);
        detectInfo.setText ("Listening to the track" + juce::String::fromUTF8 ("\xe2\x80\xa6"), theme::accent);
        const auto audio = track->audio;
        const juce::Component::SafePointer<TempoPanel> safe (this);
        std::thread ([audio, safe]
        {
            const auto result = detectTempo (*audio);
            juce::MessageManager::callAsync ([safe, result]
            {
                if (safe != nullptr && ! safe->isFinished()) safe->detectionFinished (result);
            });
        }).detach();
    }

    void detectionFinished (const TempoEstimate& e)
    {
        detecting = false;
        detect.setEnabled (true);
        estimate = e;
        haveEstimate = e.bpm > 0.0 && e.confidence > 0.0f;
        useDetected.setEnabled (haveEstimate);
        if (haveEstimate)
            detectInfo.setText (text::number (e.bpm, 1) + " bpm" + dot + juce::String (juce::roundToInt (e.confidence * 100.0f)) + " % sure", theme::text);
        else
            detectInfo.setText ("No steady tempo found", theme::warn);
    }

    Form form;
    ValueField tempo;
    juce::TextButton halve, twice, tap, detect, useDetected;
    TextLine tapInfo, detectInfo, slash, signatureInfo;
    juce::ComboBox numeratorBox, denominatorBox;
    juce::ToggleButton keepSeconds, keepMusical;

    double bpm = 120.0, dragBase = 120.0;
    int numerator = 4, denominator = 4;
    edit::NoteTiming timing = edit::NoteTiming::KeepSeconds;
    bool tempoTouched = false, signatureTouched = false, detecting = false, haveEstimate = false;
    TempoEstimate estimate;
    std::vector<double> taps;
};
} // namespace

void showTempoDialog (AppContext& ctx, juce::Component* anchor)
{
    if (auto* open = findDialog (ctx, "tempo"))
    {
        open->toFront (true);
        return;
    }
    showDialog (ctx, std::make_unique<TempoPanel> (ctx), anchor);
}
} // namespace vm::ui
