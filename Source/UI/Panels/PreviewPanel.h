// A dialog whose controls are applied live: while it is open the document shows "the state when the dialog
// opened + the current settings" (a session gesture), OK keeps that as one undo step, Cancel restores.
#pragma once
#include "UI/Panels/DialogPanel.h"

namespace vm::ui::panels
{
class PreviewPanel : public DialogPanel
{
public:
    PreviewPanel (AppContext& c, juce::String title, juce::String undoName) : DialogPanel (c, std::move (title)), name (std::move (undoName))
    {
        setButtons ("OK", "Cancel");
    }

protected:
    /** Applies the current settings to the document as it was when the dialog opened. */
    virtual void applySettings (Document&) = 0;

    /** Call when a control changed. The first call starts the preview. */
    void settingsChanged()
    {
        if (isFinished()) return;
        const juce::ScopedValueSetter<bool> guard (acting, true);
        if (! previewing)
        {
            session.beginGesture (name);
            previewing = true;
        }
        session.updateGesture ([this] (Document& d)
        {
            applySettings (d);
            return RenderRanges {};
        });
    }

    void finishing (bool accepted) override
    {
        if (! previewing) return;
        previewing = false;
        const juce::ScopedValueSetter<bool> guard (acting, true);
        if (! session.isGestureActive()) return;
        if (accepted) session.endGesture();
        else session.cancelGesture();
    }

    /** Somebody else ended our gesture (another edit, undo): the preview is no longer ours to cancel. */
    void undoStateChanged() override { checkGesture(); }
    void documentUpdated (const DocumentChange&) override { checkGesture(); }

    bool isPreviewing() const { return previewing; }

private:
    void checkGesture()
    {
        if (acting || ! previewing || isFinished()) return;
        if (session.isGestureActive()) return;
        previewing = false;
        finish (false);
    }

    juce::String name;
    bool previewing = false, acting = false;
};

/** A horizontal percent slider with its value box at the right. */
inline void configurePercentSlider (juce::Slider& s, double minimum, double maximum, double value)
{
    s.setSliderStyle (juce::Slider::LinearHorizontal);
    s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 62, theme::controlHeight);
    s.setRange (minimum, maximum, 1.0);
    s.setValue (value, juce::dontSendNotification);
    s.setTextValueSuffix (" %");
    s.setDoubleClickReturnValue (true, value);
}

/** What a macro dialog works on: the selected notes, or all notes of the active track when nothing is selected. */
struct MacroScope
{
    edit::NoteIds ids;
    std::vector<TrackId> tracks; // the tracks those notes are on
    juce::String description;
    int notes = 0, pitched = 0, sibilant = 0, tunedByHand = 0;
    bool usable() const { return notes > 0; }

    static MacroScope from (const AppContext&);
    /** Runs op on every track that holds notes of the scope. */
    template <typename Op>
    void forEachTrack (Document& doc, Op&& op) const
    {
        for (auto& t : doc.tracks)
            if (std::find (tracks.begin(), tracks.end(), t.id) != tracks.end()) op (t);
    }
};
} // namespace vm::ui::panels
