// PLACEHOLDER root editor. Replaced by the shell (bars, panels, layout, menus, commands).
// NOTE-EDITOR BUILDER: this copy carries throwaway test hooks (keys, a few command handlers, environment
// variables) used to drive the note editor headlessly. Nothing depends on it; it is discarded at merge.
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
        : AudioProcessorEditor (p), ctx ((applyArguments(), p.engine()), p.isStandalone()), noteEditor (ctx), inspector (ctx)
    {
        using vm::ui::Command;
        addAndMakeVisible (noteEditor);
        addAndMakeVisible (inspector);
        setResizable (true, true);
        setWantsKeyboardFocus (true);
        const auto env = [] (const char* name) { return juce::SystemStats::getEnvironmentVariable (name, {}); };
        showInspector = env ("VIBEMELO_NO_INSPECTOR").isEmpty();
        const auto size = juce::StringArray::fromTokens (env ("VIBEMELO_WINDOW_SIZE"), "x", {});
        if (size.size() == 2) setSize (size[0].getIntValue(), size[1].getIntValue() - 60); // the standalone adds a title bar and a notice bar
        else setSize (1280, 800);
        if (env ("VIBEMELO_TOOL").isNotEmpty()) ctx.view.setTool (vm::ui::Tool (env ("VIBEMELO_TOOL").getIntValue()));

        // throwaway handlers so that the context menu and the keyboard have something to call
        auto& s = ctx.session;
        const auto onTrack = [this] (const juce::String& name, std::function<void (vm::Document&, vm::Track&, const vm::edit::NoteIds&)> fn)
        {
            const auto ids = ctx.selectedNotes();
            const auto id = ctx.session.activeTrackId();
            ctx.session.perform (name, [=] (vm::Document& d) { if (auto* t = d.findTrack (id)) fn (d, *t, ids); return vm::RenderRanges(); });
        };
        const auto hasSelection = [this] { return ! ctx.session.selection().empty(); };
        ctx.commands.set (Command::Delete, [=] { onTrack ("Delete", [] (auto&, auto& t, auto& ids) { vm::edit::deleteNotes (t, ids); }); }, hasSelection);
        ctx.commands.set (Command::SelectAll, [this] { ctx.session.selectAll (ctx.session.activeTrackId()); });
        ctx.commands.set (Command::DeselectAll, [&s] { s.clearSelection(); });
        ctx.commands.set (Command::SelectSamePitch, [this]
        {
            if (const auto* t = ctx.activeTrack())
            {
                const auto ids = vm::edit::notesWithSamePitch (*t, ctx.selectedNotes());
                ctx.session.setSelection ({ ids.begin(), ids.end() });
            }
        }, hasSelection);
        ctx.commands.set (Command::ToggleMute, [=] { onTrack ("Mute", [] (auto&, auto& t, auto& ids) { vm::edit::toggleMuted (t, ids); }); }, hasSelection);
        ctx.commands.set (Command::MergeNotes, [=] { onTrack ("Merge", [] (auto&, auto& t, auto& ids) { vm::edit::mergeNotes (t, ids); }); }, hasSelection);
        ctx.commands.set (Command::ResetAll, [=] { onTrack ("Reset", [] (auto&, auto& t, auto& ids) { vm::edit::resetEdits (t, ids); }); }, hasSelection);
        ctx.commands.set (Command::ResetPitchCenter, [=] { onTrack ("Reset Pitch", [] (auto&, auto& t, auto& ids) { vm::edit::resetEdits (t, ids, vm::edit::Reset::PitchCenter); }); }, hasSelection);
        ctx.commands.set (Command::Undo, [&s] { s.undo(); }, [&s] { return s.canUndo(); });
        ctx.commands.set (Command::Redo, [&s] { s.redo(); }, [&s] { return s.canRedo(); });

        juce::Timer::callAfterDelay (1500, [safe = juce::Component::SafePointer<VibeMeloEditor> (this)]
        {
            if (safe == nullptr) return;
            const auto r = safe->noteEditor.localAreaToGlobal (safe->noteEditor.canvasBounds());
            std::fprintf (stderr, "[canvas] %d %d %d %d\n", r.getX(), r.getY(), r.getWidth(), r.getHeight());
        });
        // Test hook used by scripts/linux/shot.sh: VIBEMELO_OPEN=<audio or .vibemelo file> loads it at startup.
        const auto open = env ("VIBEMELO_OPEN");
        if (open.isNotEmpty())
        {
            const juce::File f (open);
            if (f.hasFileExtension ("vibemelo")) p.engine().loadProject (f);
            else p.engine().importFile (f);
        }
    }
    /** Command line "--name=value" becomes the environment variable VIBEMELO_NAME (shot.sh passes app arguments, not the environment). */
    static void applyArguments()
    {
        for (const auto& arg : juce::JUCEApplicationBase::getCommandLineParameterArray())
            if (arg.startsWith ("--"))
            {
                const auto name = "VIBEMELO_" + arg.substring (2).upToFirstOccurrenceOf ("=", false, false).toUpperCase().replaceCharacter ('-', '_');
                const auto value = arg.contains ("=") ? arg.fromFirstOccurrenceOf ("=", false, false) : juce::String ("1");
                ::setenv (name.toRawUTF8(), value.toRawUTF8(), 1);
            }
    }
    void resized() override
    {
        auto r = getLocalBounds();
        inspector.setVisible (showInspector);
        if (showInspector) inspector.setBounds (r.removeFromLeft (vm::ui::theme::sidePanelWidth));
        noteEditor.setBounds (r);
    }
    bool keyPressed (const juce::KeyPress& k) override
    {
        using vm::ui::Command;
        using vm::ui::Tool;
        auto& v = ctx.view;
        const auto c = k.getTextCharacter();
        if (k.getModifiers().isCtrlDown())
        {
            if (k.getKeyCode() == 'z' || k.getKeyCode() == 'Z') return ctx.commands.perform (k.getModifiers().isShiftDown() ? Command::Redo : Command::Undo);
            if (k.getKeyCode() == 'a' || k.getKeyCode() == 'A') return ctx.commands.perform (Command::SelectAll);
            return false;
        }
        if (c >= '0' && c <= '9') { v.setTool (Tool (c == '0' ? 9 : c - '1')); return true; }
        switch (c)
        {
            case 'q': v.setTool (Tool::Separation); return true;
            case 'w': v.setTool (Tool::Scroll); return true;
            case 'e': v.setTool (Tool::Zoom); return true;
            case 'c': v.showChordLane = ! v.showChordLane; v.changed(); return true;
            case 't': v.showTempoLane = ! v.showTempoLane; v.changed(); return true;
            case 'u': v.showPitchCurves = ! v.showPitchCurves; v.changed(); return true;
            case 'f': return ctx.commands.perform (Command::ZoomToFit);
            case 's': return ctx.commands.perform (Command::ZoomToSelection);
            case '+': return ctx.commands.perform (Command::ZoomInTime);
            case '-': return ctx.commands.perform (Command::ZoomOutTime);
            case '>': return ctx.commands.perform (Command::ZoomInPitch);
            case '<': return ctx.commands.perform (Command::ZoomOutPitch);
            case ' ': ctx.engine.togglePlay(); return true;
            case 'p': // there is no audio device in the test container: drive the engine from a timer instead
                ctx.engine.prepare (44100.0, 512);
                ctx.engine.togglePlay();
                fakeAudio.owner = this;
                if (ctx.engine.isPlaying()) fakeAudio.startTimerHz (100); else fakeAudio.stopTimer();
                return true;
            case 'k': ctx.engine.saveProject (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vm-harness.vibemelo")); return true;
            case 'l': ctx.engine.loadProject (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vm-harness.vibemelo")); return true;
            case 'x': // many notes: split every note in two, three times over
                ctx.session.perform ("Test Many Notes", [id = ctx.session.activeTrackId()] (vm::Document& d)
                {
                    for (int round = 0; round < 3; ++round)
                        if (const auto* t = d.findTrack (id))
                        {
                            std::vector<std::pair<vm::NoteId, double>> cuts;
                            for (const auto& n : t->notes) cuts.push_back ({ n.id, (n.start + n.end) * 0.5 });
                            for (const auto& c : cuts) vm::edit::splitNote (d, id, c.first, c.second);
                        }
                    return vm::RenderRanges();
                });
                return true;
            case 'h': // a few chords
                ctx.session.perform ("Test Chords", [] (vm::Document& d)
                {
                    const char* symbols[] = { "Dm", "Bb", "F", "C7", "Gm7", "A7" };
                    for (int i = 0; i < 6; ++i) vm::edit::setChord (d, i * 4.0, i * 4.0 + 4.0, std::string_view (symbols[i]));
                    return vm::RenderRanges();
                });
                return true;
            case 'd': // a copy of the active track, a third up, shown for reference
                ctx.session.perform ("Test Reference", [id = ctx.session.activeTrackId()] (vm::Document& d)
                {
                    if (const auto* t = d.findTrack (id))
                    {
                        auto copy = *t;
                        copy.id = d.newId();
                        copy.name += " ref";
                        copy.showAsReference = true;
                        for (auto& n : copy.notes) { n.id = d.newId(); n.pitchShift += 4.0f; }
                        d.tracks.push_back (std::move (copy));
                    }
                    return vm::RenderRanges();
                });
                return true;
            default: break;
        }
        return false;
    }

private:
    struct FakeAudio : juce::Timer
    {
        VibeMeloEditor* owner = nullptr;
        juce::AudioBuffer<float> buffer { 2, 441 };
        void timerCallback() override { buffer.clear(); owner->ctx.engine.process (buffer, nullptr); }
    };
    FakeAudio fakeAudio;
    vm::ui::AppContext ctx;
    vm::ui::NoteEditorPanel noteEditor;
    vm::ui::InspectorPanel inspector;
    bool showInspector = true;
};
