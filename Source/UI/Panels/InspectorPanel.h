// PLACEHOLDER. Side panel with the properties of the active track, the selected notes and the project.
#pragma once
#include "UI/AppContext.h"

namespace vm::ui
{
class InspectorPanel : public juce::Component
{
public:
    explicit InspectorPanel (AppContext& c) : ctx (c) {}
    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::panel);
        g.setColour (theme::textFaint);
        g.drawText ("inspector", getLocalBounds(), juce::Justification::centred);
    }

private:
    AppContext& ctx;
};
} // namespace vm::ui
