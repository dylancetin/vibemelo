// PLACEHOLDER. Tempo editor lane, hosted by the note editor above the note canvas when view.showTempoLane is on.
// Its x axis is the note canvas' time axis: the host places it so that its left edge is the canvas' left edge.
#pragma once
#include "UI/AppContext.h"

namespace vm::ui
{
class TempoLane : public juce::Component
{
public:
    explicit TempoLane (AppContext& c) : ctx (c) {}
    /** Height the lane wants when shown. */
    static int preferredHeight() { return 96; }
    void paint (juce::Graphics& g) override { g.fillAll (theme::panelRaised); }

private:
    AppContext& ctx;
};
} // namespace vm::ui
