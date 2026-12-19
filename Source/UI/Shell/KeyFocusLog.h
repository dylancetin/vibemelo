// Opt-in diagnostic log of keyboard focus and key presses in the plugin editor, for finding out where a host's key
// presses go (R2-03: in Logic every key went to the host). Off unless the file "keys.enable" exists in the log
// folder; then lines go to "keys.log" next to it:
//   macOS                ~/Library/Logs/VibeMelo/keys.enable  ->  ~/Library/Logs/VibeMelo/keys.log
//   Windows / Linux      <user app data>/VibeMelo/Logs/keys.enable
// Message thread only. When off, every call is one bool test.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace vm::ui::keylog
{
/** The folder holding keys.enable and keys.log. */
juce::File folder();
/** Tests only: use another folder (an empty File restores the default). Call refresh() afterwards. */
void setFolderForTesting (const juce::File&);

/** Looks for the enable file again (cheap; called whenever an editor opens). Returns enabled(). */
bool refresh();
bool enabled();

/** Appends one time-stamped line and flushes it. Does nothing when disabled. */
void write (const juce::String& line);

/** A component and its ancestors by class name, nearest first: "NoteCanvas < NoteEditorPanel < VibeMeloEditor";
    "none" for nullptr. At most `depth` names. */
juce::String describe (const juce::Component*, int depth = 5);
/** Key as text with its code and modifiers, e.g. "Delete (code 127, mods 0)". */
juce::String describe (const juce::KeyPress&);
} // namespace vm::ui::keylog
