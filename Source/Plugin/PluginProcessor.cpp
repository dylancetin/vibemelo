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

/** What to tell the host when the project changed (R1b-05): "the state changed, not a parameter". VST3 turns this
    into IComponentHandler2::setDirty. JUCE 8's AU wrapper ignores that flag on its own and only posts
    kAudioUnitProperty_ClassInfo (which makes Logic mark its project as modified) together with another flag; of
    those, parameterInfoChanged has no side effect here (VibeMelo has no parameters, so the host re-reads an empty
    list), while latencyChanged would make the host recompute delay compensation and programChanged would replace
    the host's preset name. */
juce::AudioProcessorListener::ChangeDetails stateChangedDetails (juce::AudioProcessor::WrapperType wrapper)
{
    auto details = juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged (true);
    if (wrapper == juce::AudioProcessor::wrapperType_AudioUnit) details = details.withParameterInfoChanged (true);
    return details;
}
} // namespace

VibeMeloProcessor::VibeMeloProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      theEngine (engineOptions (wrapperType))
{
    // the standalone keeps its project in files (see the class comment): there is no host to tell
    if (wrapperType != wrapperType_Standalone)
        theEngine.setHostStateChangedCallback ([this] { updateHostDisplay (stateChangedDetails (wrapperType)); });
    processorLayoutsChanged();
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
