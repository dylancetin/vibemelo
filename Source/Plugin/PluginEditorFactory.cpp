// The only place where the processor meets the UI, kept apart from PluginProcessor.cpp so that the processor
// can be built and tested without any GUI code.
#include "PluginProcessor.h"
#include "UI/PluginEditor.h"

juce::AudioProcessorEditor* VibeMeloProcessor::createEditor() { return new VibeMeloEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new VibeMeloProcessor(); }
