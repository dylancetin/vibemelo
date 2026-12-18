#include "CommandInfo.h"
#include <atomic>

namespace vm::ui
{
namespace
{
using juce::KeyPress;
using juce::ModifierKeys;

constexpr int cmd = ModifierKeys::commandModifier; // Cmd on macOS, Ctrl elsewhere
constexpr int shift = ModifierKeys::shiftModifier;
constexpr int alt = ModifierKeys::altModifier;

KeyPress key (int code, int mods = 0) { return KeyPress (code, ModifierKeys (mods), 0); }

/** The four real modifiers only. */
int realModifiers (const KeyPress& k)
{
    return k.getModifiers().getRawFlags() & (ModifierKeys::shiftModifier | ModifierKeys::ctrlModifier | ModifierKeys::altModifier | ModifierKeys::commandModifier);
}

std::vector<CommandInfo> buildTable()
{
    using C = Command;
    std::vector<CommandInfo> t;
    juce::String group;
    const auto add = [&] (C c, const char* name, std::vector<KeyPress> keys = {}) { t.push_back ({ c, name, std::move (keys), group }); };

    group = "File";
    add (C::NewProject, "New Project", { key ('n', cmd) });
    add (C::OpenProject, "Open Project...", { key ('o', cmd) });
    add (C::SaveProject, "Save Project", { key ('s', cmd) });
    add (C::SaveProjectAs, "Save Project As...", { key ('s', cmd | shift) });
    add (C::ImportAudio, "Import Audio...", { key ('i', cmd) });
    add (C::ExportAudio, "Export Audio...", { key ('e', cmd) });
    add (C::AudioSettings, "Audio Settings...", { key (',', cmd) });

    group = "Edit";
    add (C::Undo, "Undo", { key ('z', cmd) });
    add (C::Redo, "Redo", { key ('z', cmd | shift), key ('y', cmd) });
    add (C::Cut, "Cut", { key ('x', cmd) });
    add (C::Copy, "Copy", { key ('c', cmd) });
    add (C::Paste, "Paste at Playhead", { key ('v', cmd) });
    add (C::Delete, "Delete", { key (KeyPress::deleteKey), key (KeyPress::backspaceKey) });
    add (C::SelectAll, "Select All", { key ('a', cmd) });
    add (C::DeselectAll, "Deselect All", { key ('a', cmd | shift) });
    add (C::InvertSelection, "Invert Selection", { key ('i', cmd | shift) });
    add (C::SelectSamePitch, "Select Same Notes");
    add (C::SelectSamePitchClass, "Select Same Notes in All Octaves");
    add (C::SelectEdited, "Select Edited Notes");

    group = "Notes";
    add (C::SplitAtPlayhead, "Split at Playhead", { key ('s') });
    add (C::MergeNotes, "Merge Notes", { key ('j', cmd) });
    add (C::ToggleMute, "Mute / Unmute Notes", { key ('m') });
    add (C::NudgePitchUp, "Pitch Up One Step", { key (KeyPress::upKey) });
    add (C::NudgePitchDown, "Pitch Down One Step", { key (KeyPress::downKey) });
    add (C::NudgeOctaveUp, "Pitch Up One Octave", { key (KeyPress::upKey, shift) });
    add (C::NudgeOctaveDown, "Pitch Down One Octave", { key (KeyPress::downKey, shift) });
    add (C::ResetPitchCenter, "Pitch Centre");
    add (C::ResetPitchModulation, "Pitch Modulation");
    add (C::ResetPitchDrift, "Pitch Drift");
    add (C::ResetFormants, "Formants");
    add (C::ResetAmplitude, "Level");
    add (C::ResetFades, "Fades");
    add (C::ResetTiming, "Timing");
    add (C::ResetTimeHandles, "Time Handles");
    add (C::ResetAttackSpeed, "Attack Speed");
    add (C::ResetAll, "All Edits", { key ('r', cmd | shift) });

    group = "Macros and Detection";
    add (C::CorrectPitchMacro, "Correct Pitch...", { key ('p', cmd | shift) });
    add (C::QuantizeTimeMacro, "Quantize Time...", { key ('t', cmd | shift) });
    add (C::LevelingMacro, "Level Notes...", { key ('l', cmd | shift) });
    add (C::SibilantBalance, "Sibilant Balance...");
    add (C::DetectKey, "Detect Key");
    add (C::DetectChords, "Detect Chords");
    add (C::DetectTempo, "Detect Tempo");
    add (C::EditScale, "Key and Scale...", { key ('k', cmd) });
    add (C::EditTempo, "Tempo and Time Signature...", { key ('t', cmd) });

    group = "Transport";
    add (C::PlayStop, "Play / Stop", { key (KeyPress::spaceKey) });
    add (C::Stop, "Stop");
    add (C::GoToStart, "Go to Start", { key (KeyPress::homeKey), key (KeyPress::returnKey) });
    add (C::GoToEnd, "Go to End", { key (KeyPress::endKey) });
    add (C::ToggleCycle, "Cycle", { key ('l') });
    add (C::CycleFromSelection, "Cycle Selection", { key ('l', shift) });
    add (C::ToggleTransfer, "Arm Transfer", { key ('r') });

    group = "View";
    add (C::ZoomInTime, "Zoom In Horizontally", { key ('=', cmd), key ('+', cmd), key ('+', cmd | shift) });
    add (C::ZoomOutTime, "Zoom Out Horizontally", { key ('-', cmd) });
    add (C::ZoomInPitch, "Zoom In Vertically", { key ('=', alt), key ('+', alt), key ('+', alt | shift) });
    add (C::ZoomOutPitch, "Zoom Out Vertically", { key ('-', alt) });
    add (C::ZoomToFit, "Zoom to Fit", { key ('0', cmd) });
    add (C::ZoomToSelection, "Zoom to Selection", { key ('0', cmd | shift), key (')', cmd | shift) });
    add (C::ToggleInspector, "Inspector", { key ('i') });
    add (C::ToggleTrackList, "Track List", { key ('t') });
    add (C::ToggleChordLane, "Chord Lane", { key ('c', shift) });
    add (C::ToggleTempoLane, "Tempo Lane", { key ('t', shift) });
    add (C::TogglePitchCurves, "Pitch Curves", { key ('p') });
    add (C::ToggleReferenceTracks, "Reference Tracks", { key ('r', shift) });
    add (C::ToggleFollowPlayhead, "Follow Playhead", { key ('f') });

    group = "Track";
    add (C::AddTrack, "Add Track from Audio File...", { key ('n', cmd | shift) });
    add (C::RemoveTrack, "Remove Track");
    add (C::ReanalyseMelodic, "Melodic");
    add (C::ReanalysePercussive, "Percussive");
    add (C::ReanalyseUniversal, "Universal");

    group = "Tools";
    add (C::ToolMain, "Main Tool", { key ('1') });
    add (C::ToolPitch, "Pitch Tool", { key ('2') });
    add (C::ToolPitchModulation, "Pitch Modulation Tool", { key ('3') });
    add (C::ToolPitchDrift, "Pitch Drift Tool", { key ('4') });
    add (C::ToolFormant, "Formant Tool", { key ('5') });
    add (C::ToolAmplitude, "Level Tool", { key ('6') });
    add (C::ToolFade, "Fade Tool", { key ('7') });
    add (C::ToolTiming, "Timing Tool", { key ('8') });
    add (C::ToolTimeHandle, "Time Handle Tool", { key ('9') });
    add (C::ToolAttackSpeed, "Attack Speed Tool", { key ('0') });
    add (C::ToolSeparation, "Separation Tool", { key ('b') });
    add (C::ToolScroll, "Scroll Tool", { key ('h') });
    add (C::ToolZoom, "Zoom Tool", { key ('z') });
    return t;
}

struct ToolEntry
{
    Tool tool;
    Command command;
    const char* hint;
};

const std::vector<ToolEntry>& toolTable()
{
    static const std::vector<ToolEntry> table {
        { Tool::Main, Command::ToolMain, "Drag a note to move it in pitch and time, its ends to stretch it. Double-click to split." },
        { Tool::Pitch, Command::ToolPitch, "Drag notes up or down. Hold Alt for fine movement, double-click to snap to the nearest pitch." },
        { Tool::PitchModulation, Command::ToolPitchModulation, "Drag up or down to widen or flatten vibrato and fast pitch movement." },
        { Tool::PitchDrift, Command::ToolPitchDrift, "Drag up or down to keep or remove slow pitch drift inside a note." },
        { Tool::Formant, Command::ToolFormant, "Drag up or down to shift the formants without changing the pitch." },
        { Tool::Amplitude, Command::ToolAmplitude, "Drag up or down to change the level. Double-click to mute or unmute." },
        { Tool::Fade, Command::ToolFade, "Drag from a note's start or end to set a fade in or fade out." },
        { Tool::Timing, Command::ToolTiming, "Drag notes left or right to move them, their ends to stretch them." },
        { Tool::TimeHandle, Command::ToolTimeHandle, "Click inside a note to add a time handle, then drag it to shape the timing within the note." },
        { Tool::AttackSpeed, Command::ToolAttackSpeed, "Drag up or down at a note's start to make its attack faster or softer." },
        { Tool::Separation, Command::ToolSeparation, "Double-click to split a note, drag a separation to move it, double-click a separation to merge." },
        { Tool::Scroll, Command::ToolScroll, "Drag to scroll the note editor." },
        { Tool::Zoom, Command::ToolZoom, "Drag to zoom: left / right for time, up / down for pitch." },
    };
    return table;
}
} // namespace

const std::vector<CommandInfo>& allCommands()
{
    static const std::vector<CommandInfo> table = buildTable();
    return table;
}

const CommandInfo& commandInfo (Command c)
{
    static const std::map<Command, std::size_t> index = []
    {
        std::map<Command, std::size_t> m;
        const auto& all = allCommands();
        for (std::size_t i = 0; i < all.size(); ++i) m[all[i].id] = i;
        return m;
    }();
    static const CommandInfo unknown { c, "?", {}, {} };
    const auto it = index.find (c);
    return it != index.end() ? allCommands()[it->second] : unknown;
}

juce::String describeKey (const KeyPress& k)
{
    if (! k.isValid()) return {};
    const auto mods = k.getModifiers();
    const int code = k.getKeyCode();

    juce::String name;
    if (code == KeyPress::spaceKey) name = "Space";
    else if (code == KeyPress::deleteKey) name = "Delete";
    else if (code == KeyPress::backspaceKey) name = "Backspace";
    else if (code == KeyPress::returnKey) name = "Return";
    else if (code == KeyPress::escapeKey) name = "Esc";
    else if (code == KeyPress::homeKey) name = "Home";
    else if (code == KeyPress::endKey) name = "End";
    else if (code == KeyPress::upKey) name = juce::String::fromUTF8 ("\xe2\x86\x91");
    else if (code == KeyPress::downKey) name = juce::String::fromUTF8 ("\xe2\x86\x93");
    else if (code == KeyPress::leftKey) name = juce::String::fromUTF8 ("\xe2\x86\x90");
    else if (code == KeyPress::rightKey) name = juce::String::fromUTF8 ("\xe2\x86\x92");
    else if (code > 32 && code < 127) name = juce::String::charToString (juce::juce_wchar (code)).toUpperCase();
    else name = k.getTextDescription();

    juce::String s;
   #if JUCE_MAC
    if (mods.isCtrlDown()) s << juce::String::fromUTF8 ("\xe2\x8c\x83");
    if (mods.isAltDown()) s << juce::String::fromUTF8 ("\xe2\x8c\xa5");
    if (mods.isShiftDown()) s << juce::String::fromUTF8 ("\xe2\x87\xa7");
    if (mods.isCommandDown()) s << juce::String::fromUTF8 ("\xe2\x8c\x98");
   #else
    if (mods.isCtrlDown()) s << "Ctrl+";
    if (mods.isAltDown()) s << "Alt+";
    if (mods.isShiftDown()) s << "Shift+";
   #endif
    return s + name;
}

juce::String shortcutText (Command c) { return describeKey (displayedKey (c)); }

juce::String commandTooltip (Command c)
{
    auto name = commandName (c).upToLastOccurrenceOf ("...", false, false);
    const auto keys = shortcutText (c);
    return keys.isEmpty() ? name : name + "  (" + keys + ")";
}

std::optional<Command> commandForKey (const KeyPress& pressed)
{
    // Compare key code and the four real modifiers only; the text character differs between platforms.
    const auto mods = realModifiers (pressed);
    const auto normalise = [] (int code) { return code < 256 ? int (juce::CharacterFunctions::toLowerCase (juce::juce_wchar (code))) : code; };
    const int code = normalise (pressed.getKeyCode());

    for (const auto& info : allCommands())
        for (const auto& k : info.keys)
            if (normalise (k.getKeyCode()) == code && realModifiers (k) == mods) return info.id;
    return std::nullopt;
}

namespace
{
std::atomic<HostKeys> currentHostKeys { HostKeys::None };
} // namespace

void setHostKeys (HostKeys h) { currentHostKeys.store (h); }
HostKeys hostKeys() { return currentHostKeys.load(); }

bool hostTakesKey (const KeyPress& k, HostKeys host)
{
    if (host != HostKeys::Logic || ! k.isValid()) return false;
    // Seen in Logic Pro (out-of-process AU): the plain number keys recall screensets (and close the plugin window),
    // Cmd+A and Shift+Cmd+P are taken by Logic's own key commands. Delete and Cmd+Z do reach the plugin.
    const int mods = realModifiers (k);
    const int code = k.getKeyCode();
    if (mods == 0 && code >= '0' && code <= '9') return true;
    const auto is = [&] (int c, int m) { return mods == m && (code == c || code == int (juce::CharacterFunctions::toUpperCase (juce::juce_wchar (c)))); };
    return is ('a', cmd) || is ('p', cmd | shift);
}

KeyPress displayedKey (Command c, HostKeys host)
{
    for (const auto& k : commandInfo (c).keys)
        if (! hostTakesKey (k, host)) return k;
    return {};
}

bool isTransportCommand (Command c)
{
    return c == Command::PlayStop || c == Command::Stop || c == Command::GoToStart || c == Command::GoToEnd;
}

bool canRunLocalTransport (const Commands& commands) { return commands.isEnabled (Command::PlayStop); }

bool editorOwnsKey (const KeyPress& key, const Commands& commands)
{
    if (const auto command = commandForKey (key))
    {
        if (isTransportCommand (*command)) return canRunLocalTransport (commands);
        if (commands.has (*command)) return true;
    }
    const int code = key.getKeyCode();
    for (const int owned : { KeyPress::deleteKey, KeyPress::backspaceKey, KeyPress::leftKey, KeyPress::rightKey, KeyPress::upKey, KeyPress::downKey,
                             KeyPress::pageUpKey, KeyPress::pageDownKey, KeyPress::homeKey, KeyPress::endKey })
        if (code == owned) return true;
    return false;
}

const std::vector<Tool>& allTools()
{
    static const std::vector<Tool> tools = []
    {
        std::vector<Tool> v;
        for (const auto& e : toolTable()) v.push_back (e.tool);
        return v;
    }();
    return tools;
}

Command commandForTool (Tool t)
{
    for (const auto& e : toolTable())
        if (e.tool == t) return e.command;
    return Command::ToolMain;
}

std::optional<Tool> toolForCommand (Command c)
{
    for (const auto& e : toolTable())
        if (e.command == c) return e.tool;
    return std::nullopt;
}

juce::String toolName (Tool t) { return commandName (commandForTool (t)); }

juce::String toolHint (Tool t)
{
    for (const auto& e : toolTable())
        if (e.tool == t) return e.hint;
    return {};
}
} // namespace vm::ui
