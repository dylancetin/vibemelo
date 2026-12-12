// The one place that names every command and defines its keyboard shortcut. Menus, tooltips, the shortcut
// list in the Help menu and the key handling of the editor all read this table.
#pragma once
#include "UI/AppContext.h"
#include <optional>

namespace vm::ui
{
struct CommandInfo
{
    Command id;
    juce::String name;                // menu text, e.g. "Split at Playhead"
    std::vector<juce::KeyPress> keys; // first = the shortcut shown to the user, the rest are accepted alternatives
    juce::String group;               // heading in the shortcut list
};

/** All commands in display order. */
const std::vector<CommandInfo>& allCommands();
const CommandInfo& commandInfo (Command);
inline juce::String commandName (Command c) { return commandInfo (c).name; }

/** "Ctrl+Shift+Z" on Windows / Linux, "⇧⌘Z" on macOS; empty for an invalid key. */
juce::String describeKey (const juce::KeyPress&);
/** Shortcut of a command as text; empty if it has none. */
juce::String shortcutText (Command);
/** "Undo (Ctrl+Z)" - name plus shortcut, for tooltips. */
juce::String commandTooltip (Command);
/** The command a key press triggers, if any. */
std::optional<Command> commandForKey (const juce::KeyPress&);

/** The command that selects a tool, and the tool a command selects. */
Command commandForTool (Tool);
std::optional<Tool> toolForCommand (Command);
/** "Pitch Tool" etc. */
juce::String toolName (Tool);
/** One line on what the tool does, for the status bar. */
juce::String toolHint (Tool);
/** All tools in toolbar order. */
const std::vector<Tool>& allTools();
} // namespace vm::ui
