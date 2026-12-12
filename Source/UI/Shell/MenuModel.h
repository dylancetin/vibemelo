// The menus (File, Edit, Notes, View, Track, Help), built from the command table: names and shortcuts come from
// CommandInfo, enabled and ticked states from ctx.commands. Used for the in-window menu bar and, in the macOS
// standalone, for the native menu bar.
#pragma once
#include "UI/Shell/ShellActions.h"

namespace vm::ui
{
class MenuModel : public juce::MenuBarModel
{
public:
    MenuModel (AppContext&, ShellActions&);

    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex (int index, const juce::String& name) override;
    void menuItemSelected (int, int) override {}

    /** Adds a command as a menu item (name, shortcut, enabled, tick from the tables). */
    static void addCommand (juce::PopupMenu&, Commands&, Command, const juce::String& nameOverride = {});
    /** The "Reset" submenu of the Notes menu; also useful for context menus. */
    static juce::PopupMenu resetMenu (Commands&);
    static juce::PopupMenu algorithmMenu (Commands&);

private:
    AppContext& ctx;
    ShellActions& actions;
};
} // namespace vm::ui
