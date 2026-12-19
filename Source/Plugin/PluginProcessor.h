// The plugin / standalone audio processor: a thin adapter between JUCE's AudioProcessor and vm::Engine.
#pragma once
#include "Engine/Engine.h"
#include <atomic>
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>

/**
    Owns the vm::Engine (and through it the vm::Session), so the document and all editing state outlive the
    editor window. The editor gets everything from engine() and engine().session().

    Standalone: the engine's own transport plays the mix; the input is not used.
    In a host: the "transfer" workflow, see vm::Engine::process and vm::Engine::setTransferArmed.

    State: getStateInformation / setStateInformation store the whole project including its audio (same bytes
    as a .vibemelo file), so a host session reopens with all edits. The standalone does not use the plugin
    state (it would put whole projects into the app's settings file); it works with project files through
    vm::Engine::saveProject / loadProject.
    In a host, every change of the project is reported to the host (debounced by the engine, see
    vm::Engine::setHostStateChangedCallback), so the host knows its project has unsaved changes and saves or
    autosaves the current state:
    - VST3 (and other non-AU wrappers): updateHostDisplay with nonParameterStateChanged (IComponentHandler2::setDirty).
    - AU: a change of the one parameter VibeMelo has, the hidden "edit revision" (stateRevisionParameter). Logic
      running AUs out of process ignores kAudioUnitProperty_ClassInfo notifications (R3-01, R3-02), but a parameter
      change is what every AU host watches. The parameter is not automatable, its value means nothing, and a value
      the host writes into it (automation, presets, undo, the generic controls view) is ignored.
*/
class VibeMeloProcessor : public juce::AudioProcessor
{
public:
    VibeMeloProcessor();
    ~VibeMeloProcessor() override;

    /** Message thread (see the threading notes in Engine.h). */
    vm::Engine& engine() noexcept { return theEngine; }
    vm::Session& session() noexcept { return theEngine.session(); }
    /** True when running as the standalone app (own transport) rather than inside a host. */
    bool isStandalone() const noexcept { return wrapperType == wrapperType_Standalone; }
    /** True while the main output has one channel: a mono insert, or one of the instances of a dual-mono insert on a
        stereo track. Follows the host's layout changes (they may come while the editor is open). Any thread. */
    bool hasMonoOutput() const noexcept { return monoOutput.load (std::memory_order_relaxed); }

    void prepareToPlay (double sampleRate, int maximumBlockSize) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    /** The input passes through; the engine drops what was playing, so that it starts clean when processing resumes. */
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processorLayoutsChanged() override;

    juce::AudioProcessorEditor* createEditor() override; // defined in PluginEditorFactory.cpp
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "VibeMelo"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    /** The AU's "edit revision" parameter (see the class comment); nullptr in the other formats. */
    juce::AudioProcessorParameter* stateRevisionParameter() const noexcept { return stateRevision; }

private:
    void hostStateChanged(); // message thread, from the engine's update()

    vm::Engine theEngine;
    juce::AudioProcessorParameter* stateRevision = nullptr; // owned by the parameter tree
    int stateRevisionCount = 0;                            // bumps so far (message thread)
    std::atomic<bool> monoOutput { false }; // see hasMonoOutput
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VibeMeloProcessor)
};
