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
    CHECK (limits.minH == EditorSize::compactMinHeight);

    const auto first = limits.openingSize (false, {});
    CHECK (fits (first, macBookAir));
    CHECK (first.x < EditorSize::preferredWidth);
    CHECK (first.x >= limits.minW && first.y >= limits.minH);
    CHECK (first.x <= juce::roundToInt (float (limits.maxW) * EditorSize::defaultWidthShare));
    CHECK (first.y <= juce::roundToInt (815.0f * EditorSize::defaultHeightShare));

    // a size remembered from a bigger screen shrinks to fit, a smaller one is kept
    CHECK (fits (limits.openingSize (true, { 1600, 1000 }), macBookAir));
    CHECK (limits.openingSize (true, { 1044, 700 }) == juce::Point<int> (1044, 700));
    // never below the minimum
    CHECK (limits.openingSize (true, { 200, 100 }) == juce::Point<int> (limits.minW, limits.minH));
}

VM_TEST ("a new editor fits below a host window placed a third of the way down a 13-inch display (R1-06)")
{
    // Logic put the top of a new plugin window at y = 275 on a 1440x900 display (user area y 25..840) and draws an
    // ~80 pt header above the editor
    const juce::Rectangle<int> macBookAir { 0, 25, 1440, 815 };
    const auto first = EditorSize::forDisplay (macBookAir).openingSize (false, {});
    constexpr int logicHeader = 80;
    CHECK (275 + logicHeader + first.y <= macBookAir.getBottom());
    // and with the window's top anywhere down to 35% of the user area
    CHECK (macBookAir.getY() + juce::roundToInt (0.35f * 815.0f) + logicHeader + first.y <= macBookAir.getBottom());
    CHECK (first.y >= EditorSize::compactMinHeight);

    // a remembered size is clamped to the display as before, not shrunk to the default
    const auto limits = EditorSize::forDisplay (macBookAir);
    CHECK (limits.openingSize (true, { 1100, 700 }) == juce::Point<int> (1100, 700));
}

VM_TEST ("a large display: the editor opens at its preferred width, at most 55% of the height")
{
    const auto limits = EditorSize::forDisplay ({ 0, 25, 2560, 1415 });
    CHECK (limits.openingSize (false, {}) == juce::Point<int> (EditorSize::preferredWidth, juce::roundToInt (1415.0f * EditorSize::defaultHeightShare)));
    CHECK (EditorSize::forDisplay ({ 0, 25, 3840, 2135 }).openingSize (false, {})
           == juce::Point<int> (EditorSize::preferredWidth, EditorSize::preferredHeight));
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
