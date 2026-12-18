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

/** Hosts whose own key commands take some keys before a plugin window sees them. */
enum class HostKeys
{
    None,
    Logic // Logic Pro / GarageBand / MainStage: number keys recall screensets, some Cmd shortcuts go to its main menu
};
/** Process-wide: which host the plugin runs in. Set by the plugin editor before it builds menus and tooltips. */
void setHostKeys (HostKeys);
HostKeys hostKeys();
/** True if the host takes this key before VibeMelo gets it, so VibeMelo must not advertise it. */
bool hostTakesKey (const juce::KeyPress&, HostKeys);
inline bool hostTakesKey (const juce::KeyPress& k) { return hostTakesKey (k, hostKeys()); }
/** The shortcut shown for a command: its first key that the host does not take; invalid if there is none. */
juce::KeyPress displayedKey (Command, HostKeys);
inline juce::KeyPress displayedKey (Command c) { return displayedKey (c, hostKeys()); }

/**
    True if a key press belongs to the editor and must never be passed on to the host, whether or not it does
    something right now: every key of a command the editor has, and the editing and navigation keys (Delete,
    Backspace, arrows, Page Up / Down, Home / End) with any modifiers. In a host an unused key goes on to the host,
    so a Delete with no note selected would delete the host's selected region. The exception are the keys of the
    transport commands: they are the editor's only while canRunLocalTransport, else the host's transport gets them.
*/
bool editorOwnsKey (const juce::KeyPress&, const Commands&);

/** Play / Stop, Stop, Go to Start / End: the commands whose keys (Space, Return, Home, End) the host also uses for
    its own transport. */
bool isTransportCommand (Command);
/**
    True if VibeMelo's own Play / Stop can run now; the single test of whether the editor keeps the transport keys.
    While it can't (no tracks; in a host, also while the host isn't processing, once local playback needs that),
    Play / Stop is disabled and Space, Return, Home and End go on to the host, which starts or moves its transport.
*/
bool canRunLocalTransport (const Commands&);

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
