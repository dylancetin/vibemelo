// PLACEHOLDER editor. Replaced by the real UI.
#pragma once
#include "Plugin/PluginProcessor.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

class VibeMeloEditor : public juce::AudioProcessorEditor
{
public:
    explicit VibeMeloEditor (VibeMeloProcessor& p) : AudioProcessorEditor (p)
    {
        setResizable (true, true);
        setSize (1200, 760);
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff17181c));
        g.setColour (juce::Colours::white);
        g.setFont (24.0f);
        g.drawText ("VibeMelo", getLocalBounds(), juce::Justification::centred);
    }
};
