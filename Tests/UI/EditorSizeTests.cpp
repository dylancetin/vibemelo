// Size of the plugin editor in a host: it opens within the display and can't grow past it (R1-06, R1-09).
#include "TestKit.h"
#include "UI/Shell/EditorSize.h"

using vm::ui::EditorSize;

namespace
{
bool fits (juce::Point<int> size, juce::Rectangle<int> userArea)
{
    return size.x + EditorSize::hostFrameWidth <= userArea.getWidth() && size.y + EditorSize::hostFrameHeight <= userArea.getHeight();
}
} // namespace

VM_TEST ("a 13-inch laptop display: the editor opens with room to spare")
{
    const juce::Rectangle<int> macBookAir { 0, 25, 1440, 815 }; // 1440x900 points without menu bar and dock
    const auto limits = EditorSize::forDisplay (macBookAir);
    CHECK (limits.maxW == 1440 - EditorSize::hostFrameWidth);
    CHECK (limits.maxH == 815 - EditorSize::hostFrameHeight);
    CHECK (limits.minW == EditorSize::minWidth);
    CHECK (limits.minH == EditorSize::minHeight);

    const auto first = limits.openingSize (false, {});
    CHECK (fits (first, macBookAir));
    CHECK (first.x < EditorSize::preferredWidth);
    CHECK (first.x >= limits.minW && first.y >= limits.minH);
    CHECK (first.x <= juce::roundToInt (float (limits.maxW) * EditorSize::defaultShare));

    // a size remembered from a bigger screen shrinks to fit, a smaller one is kept
    CHECK (fits (limits.openingSize (true, { 1600, 1000 }), macBookAir));
    CHECK (limits.openingSize (true, { 1044, 700 }) == juce::Point<int> (1044, 700));
    // never below the minimum
    CHECK (limits.openingSize (true, { 200, 100 }) == juce::Point<int> (limits.minW, limits.minH));
}

VM_TEST ("a large display: the editor opens at its preferred size")
{
    const auto limits = EditorSize::forDisplay ({ 0, 25, 2560, 1415 });
    CHECK (limits.openingSize (false, {}) == juce::Point<int> (EditorSize::preferredWidth, EditorSize::preferredHeight));
    CHECK (limits.openingSize (true, { 2400, 1300 }) == juce::Point<int> (2400, 1300)); // fits 2544x1319
}

VM_TEST ("a display smaller than the minimum size: the minimum gives way")
{
    const juce::Rectangle<int> small { 0, 0, 1024, 640 };
    const auto limits = EditorSize::forDisplay (small);
    CHECK (limits.minW <= limits.maxW && limits.minH <= limits.maxH);
    CHECK (fits (limits.openingSize (false, {}), small));
    CHECK (fits (limits.openingSize (true, { 1280, 800 }), small));
}

VM_TEST ("no display known: no upper limit")
{
    const auto limits = EditorSize::forDisplay ({});
    CHECK (limits.maxW >= 10000 && limits.maxH >= 10000);
    CHECK (limits.openingSize (false, {}) == juce::Point<int> (EditorSize::preferredWidth, EditorSize::preferredHeight));
    CHECK (limits.openingSize (true, { 1500, 900 }) == juce::Point<int> (1500, 900));
}
