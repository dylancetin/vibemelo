// Side panel with the properties of the active track, the selected notes and the project, in three collapsible
// sections. It follows the session through SessionListener; every edit goes through Session::perform or a
// session gesture (while a value is dragged), so it is undoable and audible at once.
#pragma once
#include "UI/AppContext.h"

namespace vm::ui
{
class InspectorPanel : public juce::Component
{
public:
    explicit InspectorPanel (AppContext& c);
    ~InspectorPanel() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace vm::ui
