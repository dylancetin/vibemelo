// Toolbar: the editing tools, value fields for the property the current tool edits, macro buttons, snap
// controls and view toggles.
#pragma once
#include "UI/Shell/ShellActions.h"
#include "UI/Shell/ShellLayout.h"
#include "UI/Shell/Widgets.h"

namespace vm::ui
{
class ToolBar : public juce::Component, private SessionListener, private juce::ChangeListener
{
public:
    ToolBar (AppContext&, ShellActions&, ShellLayout&);
    ~ToolBar() override;

    void refresh();
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override { returnFocusToEditor (*this); }

private:
    /** What a value field shows and how it changes the selected notes. All changes are relative ("delta" in
        the field's unit), so several selected notes keep their differences. */
    struct Binding
    {
        juce::String caption, undoName, tooltip;
        bool pitchedOnly = false;
        /** The value of one note in the field's unit. */
        std::function<double (const Track&, const Note&)> value;
        std::function<juce::String (double)> format;
        /** Typed text -> the value the first note should get. */
        std::function<bool (const juce::String&, double current, double& target)> parse;
        /** Drag distance in steps -> change of the value. */
        std::function<double (double steps)> dragDelta;
        std::function<edit::EditResult (Document&, Track&, const edit::NoteIds&, double delta)> apply;
        /** Compares all notes for the "mixed" display (off for values of the selection as a whole). */
        bool perNote = true;
        juce::String editText (double v) const;
    };

    void changeListenerCallback (juce::ChangeBroadcaster*) override { refresh(); }
    void documentChanged (const DocumentChange&) override { refresh(); }
    void selectionChanged() override { refresh(); }
    void activeTrackChanged() override { refresh(); }
    void editSettingsChanged() override { refresh(); }
    void analysisProgressChanged() override { refresh(); }

    void rebuildBindings();
    void updateFields();
    /** The selected notes the binding applies to, in time order. */
    std::vector<const Note*> notesFor (const Binding&) const;
    void wireField (ValueField&, int index);
    void showPitchSnapMenu();
    void showGridMenu();

    AppContext& ctx;
    ShellActions& actions;
    ShellLayout& layout;

    std::vector<std::unique_ptr<IconButton>> toolButtons;
    ValueField fields[2];
    std::optional<Binding> bindings[2];
    Tool bindingsTool = Tool::Zoom;
    bool bindingsAsTime = false;
    IconButton macroPitch { Icon::MacroPitch }, macroTime { Icon::MacroTime }, macroLevel { Icon::MacroLevel };
    DropButton pitchSnap { Icon::Magnet }, grid { Icon::Grid };
    IconButton pitchCurves { Icon::PitchCurves }, reference { Icon::Reference }, chordLane { Icon::ChordLane }, tempoLane { Icon::TempoLane },
        follow { Icon::Follow }, audition { Icon::Audition };
    std::vector<int> separators;
    TrackId gestureTrack = 0;
    edit::NoteIds gestureNotes;
};
} // namespace vm::ui
