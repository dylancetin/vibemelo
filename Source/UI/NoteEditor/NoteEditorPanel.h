// PLACEHOLDER. The note editor: time ruler, key / chord lanes, pitch ruler, note canvas, scrollbars.
#pragma once
#include "UI/AppContext.h"

namespace vm::ui
{
class NoteEditorPanel : public juce::Component
{
public:
    explicit NoteEditorPanel (AppContext& c) : ctx (c) {}
    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::canvas);
        g.setColour (theme::textFaint);
        g.drawText ("note editor", getLocalBounds(), juce::Justification::centred);
    }

private:
    AppContext& ctx;
};
} // namespace vm::ui
