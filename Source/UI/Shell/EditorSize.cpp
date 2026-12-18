#include "EditorSize.h"

namespace vm::ui
{
EditorSize EditorSize::forDisplay (juce::Rectangle<int> userArea)
{
    EditorSize s;
    if (userArea.isEmpty()) return s; // no display known: no upper limit
    s.maxW = juce::jmax (320, userArea.getWidth() - hostFrameWidth);
    s.maxH = juce::jmax (240, userArea.getHeight() - hostFrameHeight);
    s.minW = juce::jmin (minWidth, s.maxW);
    s.minH = juce::jmin (minHeight, s.maxH);
    return s;
}

juce::Point<int> EditorSize::clamp (juce::Point<int> size) const
{
    return { juce::jlimit (minW, maxW, size.x), juce::jlimit (minH, maxH, size.y) };
}

juce::Point<int> EditorSize::openingSize (bool remembered, juce::Point<int> rememberedSize) const
{
    if (remembered) return clamp (rememberedSize);
    const auto share = [] (int room) { return juce::roundToInt (float (room) * defaultShare); };
    return clamp ({ juce::jmin (preferredWidth, share (maxW)), juce::jmin (preferredHeight, share (maxH)) });
}
} // namespace vm::ui
