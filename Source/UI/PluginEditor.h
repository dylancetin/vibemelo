// PLACEHOLDER root editor. Replaced by the shell (bars, panels, layout, menus, commands).
#pragma once
#include "Plugin/PluginProcessor.h"
#include "UI/AppContext.h"
#include "UI/NoteEditor/NoteEditorPanel.h"
#include "UI/Panels/InspectorPanel.h"
#include <juce_audio_processors/juce_audio_processors.h>

class VibeMeloEditor : public juce::AudioProcessorEditor
{
public:
    explicit VibeMeloEditor (VibeMeloProcessor& p)
        : AudioProcessorEditor (p), ctx (p.engine(), p.isStandalone()), noteEditor (ctx), inspector (ctx)
    {
        addAndMakeVisible (noteEditor);
        addAndMakeVisible (inspector);
        setResizable (true, true);
        setSize (1280, 800);
        // Test hook used by scripts/linux/shot.sh: VIBEMELO_OPEN=<audio or .vibemelo file> loads it at startup.
        const auto open = juce::SystemStats::getEnvironmentVariable ("VIBEMELO_OPEN", {});
        if (open.isNotEmpty())
        {
            const juce::File f (open);
            if (f.hasFileExtension ("vibemelo")) p.engine().loadProject (f);
            else p.engine().importFile (f);
        }
    }
    void resized() override
    {
        auto r = getLocalBounds();
        inspector.setBounds (r.removeFromLeft (vm::ui::theme::sidePanelWidth));
        noteEditor.setBounds (r);
    }

private:
    vm::ui::AppContext ctx;
    vm::ui::NoteEditorPanel noteEditor;
    vm::ui::InspectorPanel inspector;
};
