#include "PluginProcessor.h"

namespace
{
vm::Engine::Options engineOptions (juce::AudioProcessor::WrapperType wrapper)
{
    vm::Engine::Options options;
    // a plugin knows it is hosted before the host first calls processBlock (see vm::Engine::play)
    options.hosted = wrapper != juce::AudioProcessor::wrapperType_Standalone && wrapper != juce::AudioProcessor::wrapperType_Undefined;
    // The engine's update timer needs a message loop. Plugins and the standalone always have one; tools that
    // create a processor without one call engine().update() themselves.
    options.autoUpdate = juce::MessageManager::getInstanceWithoutCreating() != nullptr;
    return options;
}

/** The AU's "edit revision" (see VibeMeloProcessor): a parameter only so that AU hosts hear of plugin-only edits
    (R3-01, R3-02). Not automatable (kAudioUnitParameterFlag_NonRealTime: no automation lane, no automation
    written while the user edits during playback). Its value is a counter that wraps; nothing reads it, so a value
    the host writes (automation playback, a preset, its undo, its controls view) changes nothing. Any thread. */
class StateRevisionParameter final : public juce::AudioProcessorParameterWithID
{
public:
    static constexpr int steps = 1024; // value = count / steps, exact in float

    StateRevisionParameter()
        : AudioProcessorParameterWithID (juce::ParameterID { "stateRevision", 1 }, "Edit Revision (internal)",
                                         juce::AudioProcessorParameterWithIDAttributes().withAutomatable (false))
    {
    }

    float getValue() const override { return value.load (std::memory_order_relaxed); }
    void setValue (float v) override { value.store (v, std::memory_order_relaxed); } // stored for the host to read back, never used
    float getDefaultValue() const override { return 0.0f; }
    juce::String getText (float v, int) const override { return juce::String (juce::roundToInt (v * float (steps))); }
    float getValueForText (const juce::String& text) const override { return juce::jlimit (0.0f, 1.0f, text.getFloatValue() / float (steps)); }

private:
    std::atomic<float> value { 0.0f };
};
} // namespace

VibeMeloProcessor::VibeMeloProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      theEngine (engineOptions (wrapperType))
{
    // AU only: VST3 has setDirty for this, and a parameter would show up in every VST3 host's lists for nothing
    if (wrapperType == wrapperType_AudioUnit)
    {
        auto parameter = std::make_unique<StateRevisionParameter>();
        stateRevision = parameter.get();
        addParameter (parameter.release());
    }
    // the standalone keeps its project in files (see the class comment): there is no host to tell
    if (wrapperType != wrapperType_Standalone)
        theEngine.setHostStateChangedCallback ([this] { hostStateChanged(); });
    processorLayoutsChanged();
}

void VibeMeloProcessor::hostStateChanged()
{
    if (stateRevision == nullptr)
    {
        // VST3: IComponentHandler2::setDirty. (JUCE 8's AU wrapper would ignore this flag on its own.)
        updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
        return;
    }
    // A new value each time, also if the host wrote the next one into the parameter: a host may skip a "change"
    // to the value it already has. Bracketed like a user's touch of a control, which every AU host takes as an
    // edit of the project.
    const auto current = stateRevision->getValue();
    float next = 0.0f;
    do
    {
        stateRevisionCount = (stateRevisionCount + 1) % StateRevisionParameter::steps;
        next = float (stateRevisionCount) / float (StateRevisionParameter::steps);
    } while (juce::approximatelyEqual (next, current));
    stateRevision->beginChangeGesture();
    stateRevision->setValueNotifyingHost (next);
    stateRevision->endChangeGesture();
}

VibeMeloProcessor::~VibeMeloProcessor() = default;

void VibeMeloProcessor::prepareToPlay (double sampleRate, int maximumBlockSize) { theEngine.prepare (sampleRate, maximumBlockSize); }

void VibeMeloProcessor::releaseResources() { theEngine.release(); }

bool VibeMeloProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    const auto in = layouts.getMainInputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    // the standalone may run without an input device; in a host the edited audio replaces the input 1:1
    return in == out || in.isDisabled();
}

// JUCE calls this after every change of the bus layout (setBusesLayout etc.); the AU wrapper applies the host's layout
// in Initialize, which the host may call again while the editor is open. The editor polls hasMonoOutput().
void VibeMeloProcessor::processorLayoutsChanged() { monoOutput.store (getMainBusNumOutputChannels() == 1, std::memory_order_relaxed); }

void VibeMeloProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    const juce::ScopedNoDenormals noDenormals;

    if (wrapperType != wrapperType_Standalone)
        if (auto* playHead = getPlayHead())
            if (const auto position = playHead->getPosition())
            {
                vm::HostTransport host;
                host.playing = position->getIsPlaying();
                if (const auto samples = position->getTimeInSamples())
                {
                    host.hasTimeSamples = true;
                    host.timeSamples = *samples;
                }
                if (const auto seconds = position->getTimeInSeconds()) host.timeSeconds = *seconds;
                else if (host.hasTimeSamples) host.timeSeconds = double (host.timeSamples) / getSampleRate();
                if (const auto bpm = position->getBpm()) host.bpm = *bpm;
                if (const auto signature = position->getTimeSignature())
                {
                    host.sigNumerator = signature->numerator;
                    host.sigDenominator = signature->denominator;
                }
                theEngine.process (buffer, &host, isNonRealtime());
                return;
            }

    theEngine.process (buffer, nullptr, isNonRealtime());
}

void VibeMeloProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    theEngine.processBypassed();
    AudioProcessor::processBlockBypassed (buffer, midi);
}

void VibeMeloProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    if (wrapperType == wrapperType_Standalone) return; // see the class comment
    theEngine.saveState (dest);
}

void VibeMeloProcessor::setStateInformation (const void* data, int size)
{
    if (wrapperType == wrapperType_Standalone || data == nullptr || size <= 0) return;
    theEngine.loadState (data, std::size_t (size));
}
