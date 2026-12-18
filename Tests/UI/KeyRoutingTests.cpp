// Key routing of the editor: which keys it keeps from the host (R1-13), and which shortcuts it does not advertise
// because the host takes them first (R1-07, R1-08).
#include "TestKit.h"
#include "UI/Shell/CommandInfo.h"

using namespace vm::ui;
using juce::KeyPress;
using juce::ModifierKeys;

namespace
{
constexpr int cmd = ModifierKeys::commandModifier, shift = ModifierKeys::shiftModifier, alt = ModifierKeys::altModifier;
KeyPress key (int code, int mods = 0) { return KeyPress (code, ModifierKeys (mods), 0); }

/** The commands as the plugin has them: Delete, Undo, Select All, Play registered but with nothing to act on. */
Commands disabledEditCommands()
{
    Commands c;
    const auto never = [] { return false; };
    for (const auto command : { Command::Delete, Command::Undo, Command::Redo, Command::SelectAll, Command::PlayStop, Command::ToolFormant })
        c.set (command, [] {}, never);
    return c;
}

/** Restores the process-wide host setting at the end of a test. */
struct HostScope
{
    explicit HostScope (HostKeys h) { setHostKeys (h); }
    ~HostScope() { setHostKeys (HostKeys::None); }
};
} // namespace

VM_TEST ("Delete and Backspace with nothing to delete stay in the editor")
{
    const auto commands = disabledEditCommands();
    CHECK (! commands.perform (Command::Delete)); // nothing selected: the command does nothing ...
    CHECK (editorOwnsKey (key (KeyPress::deleteKey), commands)); // ... but the key must not reach the host
    CHECK (editorOwnsKey (key (KeyPress::backspaceKey), commands));
    // also with modifiers, and when the command is not there at all
    CHECK (editorOwnsKey (key (KeyPress::deleteKey, cmd), commands));
    CHECK (editorOwnsKey (key (KeyPress::backspaceKey, alt | shift), commands));
    CHECK (editorOwnsKey (key (KeyPress::deleteKey), Commands {}));
}

VM_TEST ("navigation keys stay in the editor with any modifiers")
{
    const Commands none;
    for (const int code : { KeyPress::leftKey, KeyPress::rightKey, KeyPress::upKey, KeyPress::downKey, KeyPress::pageUpKey, KeyPress::pageDownKey,
                            KeyPress::homeKey, KeyPress::endKey })
    {
        // plain Home / End are transport keys (Go to Start / End): see the transport tests
        if (code != KeyPress::homeKey && code != KeyPress::endKey) CHECK (editorOwnsKey (key (code), none));
        CHECK (editorOwnsKey (key (code, alt), none)); // Alt+arrow nudges regions in some hosts
        CHECK (editorOwnsKey (key (code, cmd | shift), none));
    }
}

VM_TEST ("keys of the editor's commands stay in it even when the command is disabled")
{
    const auto commands = disabledEditCommands();
    CHECK (editorOwnsKey (key ('z', cmd), commands));
    CHECK (editorOwnsKey (key ('z', cmd | shift), commands));
    CHECK (editorOwnsKey (key ('y', cmd), commands)); // the alternative Redo key
    CHECK (editorOwnsKey (key ('a', cmd), commands));
    CHECK (editorOwnsKey (key ('A', cmd), commands)); // the key code may come upper case
    CHECK (editorOwnsKey (key ('5'), commands));
}

VM_TEST ("transport keys go to the host while Play / Stop can't run")
{
    // no tracks (and, in a host, not processing): Play / Stop is disabled, so Space must start the host's transport
    const auto commands = disabledEditCommands();
    CHECK (! canRunLocalTransport (commands));
    for (const int code : { KeyPress::spaceKey, KeyPress::returnKey, KeyPress::homeKey, KeyPress::endKey })
        CHECK (! editorOwnsKey (key (code), commands));
    CHECK (! editorOwnsKey (key (KeyPress::spaceKey), Commands {}));
    // other keys of disabled commands stay in the editor
    CHECK (editorOwnsKey (key (KeyPress::deleteKey), commands));
    CHECK (editorOwnsKey (key ('z', cmd), commands));
}

VM_TEST ("transport keys stay in the editor while Play / Stop can run")
{
    auto commands = disabledEditCommands();
    commands.set (Command::PlayStop, [] {}); // a track to play
    commands.set (Command::GoToStart, [] {});
    commands.set (Command::GoToEnd, [] {}, [] { return false; }); // disabled itself: still ours while the transport is
    CHECK (canRunLocalTransport (commands));
    for (const int code : { KeyPress::spaceKey, KeyPress::returnKey, KeyPress::homeKey, KeyPress::endKey })
        CHECK (editorOwnsKey (key (code), commands));
    CHECK (isTransportCommand (Command::PlayStop) && isTransportCommand (Command::GoToStart) && ! isTransportCommand (Command::Delete));
}

VM_TEST ("other keys go on to the host")
{
    const auto commands = disabledEditCommands();
    CHECK (! editorOwnsKey (key ('x'), commands));              // no command
    CHECK (! editorOwnsKey (key ('o', cmd), commands));         // Open Project: a command the plugin does not have
    CHECK (! editorOwnsKey (key (KeyPress::escapeKey), commands)); // the host may close its window with it
    CHECK (! editorOwnsKey (key (KeyPress::tabKey), commands)); // focus traversal
    CHECK (! editorOwnsKey (key ('6'), commands));              // Level Tool: not registered here
}

VM_TEST ("in Logic the number keys and Cmd+A, Shift+Cmd+P are not advertised")
{
    CHECK (hostTakesKey (key ('5'), HostKeys::Logic));
    CHECK (hostTakesKey (key ('0'), HostKeys::Logic));
    CHECK (hostTakesKey (key ('a', cmd), HostKeys::Logic));
    CHECK (hostTakesKey (key ('A', cmd), HostKeys::Logic));
    CHECK (hostTakesKey (key ('p', cmd | shift), HostKeys::Logic));
    CHECK (hostTakesKey (key ('P', cmd | shift), HostKeys::Logic));
    CHECK (! hostTakesKey (key ('z', cmd), HostKeys::Logic)); // reaches the plugin in Logic
    CHECK (! hostTakesKey (key (KeyPress::deleteKey), HostKeys::Logic));
    CHECK (! hostTakesKey (key ('a', cmd | shift), HostKeys::Logic));
    CHECK (! hostTakesKey (key ('p'), HostKeys::Logic));
    CHECK (! hostTakesKey (key ('5'), HostKeys::None));
    CHECK (! hostTakesKey (key ('a', cmd), HostKeys::None));

    CHECK (! displayedKey (Command::ToolFormant, HostKeys::Logic).isValid());
    CHECK (displayedKey (Command::ToolFormant, HostKeys::None) == key ('5'));
    CHECK (! displayedKey (Command::SelectAll, HostKeys::Logic).isValid());
    CHECK (! displayedKey (Command::CorrectPitchMacro, HostKeys::Logic).isValid());
    CHECK (displayedKey (Command::Redo, HostKeys::Logic) == key ('z', cmd | shift));
    CHECK (displayedKey (Command::ToolZoom, HostKeys::Logic) == key ('z'));
}

VM_TEST ("tooltips and menus in Logic do not promise keys that Logic takes")
{
    const HostScope logic (HostKeys::Logic);
    CHECK (shortcutText (Command::ToolFormant).isEmpty());
    CHECK (commandTooltip (Command::ToolFormant) == "Formant Tool");
    CHECK (shortcutText (Command::SelectAll).isEmpty());
    CHECK (shortcutText (Command::Undo).isNotEmpty());
    CHECK (commandTooltip (Command::ToolScroll).endsWith ("(H)"));
    for (const auto tool : allTools())
    {
        const auto& keys = commandInfo (commandForTool (tool)).keys;
        const bool digit = ! keys.empty() && keys.front().getKeyCode() >= '0' && keys.front().getKeyCode() <= '9';
        CHECK (shortcutText (commandForTool (tool)).isEmpty() == digit);
    }
    // a key that does arrive still works
    CHECK (commandForKey (key ('5')) == Command::ToolFormant);
}

VM_TEST ("outside Logic every shortcut is shown")
{
    setHostKeys (HostKeys::None);
    CHECK (commandTooltip (Command::ToolFormant) == "Formant Tool  (5)");
    CHECK (shortcutText (Command::SelectAll).isNotEmpty());
}
