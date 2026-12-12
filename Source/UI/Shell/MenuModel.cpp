#include "MenuModel.h"
#include "UI/Shell/CommandInfo.h"

namespace vm::ui
{
MenuModel::MenuModel (AppContext& c, ShellActions& a) : ctx (c), actions (a) {}

juce::StringArray MenuModel::getMenuBarNames() { return { "File", "Edit", "Notes", "View", "Track", "Help" }; }

void MenuModel::addCommand (juce::PopupMenu& menu, Commands& commands, Command c, const juce::String& nameOverride)
{
    juce::PopupMenu::Item item (nameOverride.isNotEmpty() ? nameOverride : commandName (c));
    item.itemID = 1 + int (c);
    item.isEnabled = commands.isEnabled (c);
    item.isTicked = commands.isTicked (c);
    item.shortcutKeyDescription = shortcutText (c);
    item.action = [&commands, c] { commands.perform (c); };
    menu.addItem (std::move (item));
}

juce::PopupMenu MenuModel::resetMenu (Commands& commands)
{
    using C = Command;
    juce::PopupMenu m;
    for (const auto c : { C::ResetPitchCenter, C::ResetPitchModulation, C::ResetPitchDrift, C::ResetFormants }) addCommand (m, commands, c);
    m.addSeparator();
    for (const auto c : { C::ResetAmplitude, C::ResetFades }) addCommand (m, commands, c);
    m.addSeparator();
    for (const auto c : { C::ResetTiming, C::ResetTimeHandles, C::ResetAttackSpeed }) addCommand (m, commands, c);
    m.addSeparator();
    addCommand (m, commands, C::ResetAll);
    return m;
}

juce::PopupMenu MenuModel::algorithmMenu (Commands& commands)
{
    using C = Command;
    juce::PopupMenu m;
    for (const auto c : { C::ReanalyseMelodic, C::ReanalysePercussive, C::ReanalyseUniversal }) addCommand (m, commands, c);
    return m;
}

juce::PopupMenu MenuModel::getMenuForIndex (int index, const juce::String&)
{
    using C = Command;
    auto& cmd = ctx.commands;
    juce::PopupMenu m;
    const auto add = [&] (std::initializer_list<C> list)
    {
        for (const auto c : list) addCommand (m, cmd, c);
    };

    switch (index)
    {
        case 0: // File
            if (ctx.standalone)
            {
                add ({ C::NewProject, C::OpenProject });
                m.addSeparator();
                add ({ C::SaveProject, C::SaveProjectAs });
                m.addSeparator();
            }
            add ({ C::ImportAudio, C::ExportAudio });
            if (ctx.standalone)
            {
                m.addSeparator();
                add ({ C::AudioSettings });
               #if ! JUCE_MAC
                m.addSeparator();
                juce::PopupMenu::Item quit ("Quit");
                quit.itemID = 9001;
                quit.shortcutKeyDescription = describeKey (juce::KeyPress ('q', juce::ModifierKeys::commandModifier, 0));
                quit.action = []
                {
                    if (auto* app = juce::JUCEApplicationBase::getInstance()) app->systemRequestedQuit();
                };
                m.addItem (std::move (quit));
               #endif
            }
            break;

        case 1: // Edit
        {
            const auto undoName = ctx.session.undoName(), redoName = ctx.session.redoName();
            addCommand (m, cmd, C::Undo, undoName.isNotEmpty() ? "Undo " + undoName : juce::String());
            addCommand (m, cmd, C::Redo, redoName.isNotEmpty() ? "Redo " + redoName : juce::String());
            m.addSeparator();
            add ({ C::Cut, C::Copy, C::Paste, C::Delete });
            m.addSeparator();
            add ({ C::SelectAll, C::DeselectAll, C::InvertSelection });
            m.addSeparator();
            add ({ C::SelectSamePitch, C::SelectSamePitchClass, C::SelectEdited });
            break;
        }

        case 2: // Notes
            add ({ C::SplitAtPlayhead, C::MergeNotes, C::ToggleMute });
            m.addSeparator();
            add ({ C::NudgePitchUp, C::NudgePitchDown, C::NudgeOctaveUp, C::NudgeOctaveDown });
            m.addSeparator();
            add ({ C::CorrectPitchMacro, C::QuantizeTimeMacro, C::LevelingMacro, C::SibilantBalance });
            m.addSeparator();
            m.addSubMenu ("Reset", resetMenu (cmd));
            m.addSeparator();
            {
                juce::PopupMenu tools;
                for (const auto tool : allTools())
                {
                    if (tool == Tool::Scroll) tools.addSeparator();
                    addCommand (tools, cmd, commandForTool (tool));
                }
                m.addSubMenu ("Tool", tools);
            }
            break;

        case 3: // View
            add ({ C::ToggleTrackList, C::ToggleInspector });
            m.addSeparator();
            add ({ C::TogglePitchCurves, C::ToggleReferenceTracks, C::ToggleChordLane, C::ToggleTempoLane });
            m.addSeparator();
            add ({ C::ToggleFollowPlayhead });
            {
                juce::PopupMenu::Item audition ("Play Notes While Editing");
                audition.itemID = 9002;
                audition.isTicked = ctx.view.auditionOnEdit;
                audition.action = [this]
                {
                    ctx.view.auditionOnEdit = ! ctx.view.auditionOnEdit;
                    ctx.view.changed();
                };
                m.addItem (std::move (audition));
            }
            m.addSeparator();
            add ({ C::ZoomInTime, C::ZoomOutTime, C::ZoomInPitch, C::ZoomOutPitch });
            m.addSeparator();
            add ({ C::ZoomToFit, C::ZoomToSelection });
            m.addSeparator();
            {
                juce::PopupMenu transport;
                for (const auto c : { C::PlayStop, C::GoToStart, C::GoToEnd }) addCommand (transport, cmd, c);
                transport.addSeparator();
                for (const auto c : { C::ToggleCycle, C::CycleFromSelection }) addCommand (transport, cmd, c);
                if (! ctx.standalone)
                {
                    transport.addSeparator();
                    addCommand (transport, cmd, C::ToggleTransfer);
                }
                m.addSubMenu ("Transport", transport);
            }
            break;

        case 4: // Track
            add ({ C::AddTrack, C::RemoveTrack });
            m.addSeparator();
            m.addSubMenu ("Algorithm", algorithmMenu (cmd), ctx.activeTrack() != nullptr);
            m.addSeparator();
            add ({ C::EditScale, C::EditTempo });
            m.addSeparator();
            add ({ C::DetectKey, C::DetectChords, C::DetectTempo });
            break;

        case 5: // Help
        {
            juce::PopupMenu::Item shortcuts ("Keyboard Shortcuts");
            shortcuts.itemID = 9003;
            shortcuts.action = [this] { actions.showShortcuts(); };
            m.addItem (std::move (shortcuts));
            juce::PopupMenu::Item about ("About VibeMelo");
            about.itemID = 9004;
            about.action = [this] { actions.showAbout(); };
            m.addItem (std::move (about));
            break;
        }
        default: break;
    }
    return m;
}
} // namespace vm::ui
