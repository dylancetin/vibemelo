#include "PluginProcessor.h"
#include "UI/PluginEditor.h"

VibeMeloProcessor::VibeMeloProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
}

juce::AudioProcessorEditor* VibeMeloProcessor::createEditor() { return new VibeMeloEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new VibeMeloProcessor(); }
