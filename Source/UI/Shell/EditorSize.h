// How big the plugin editor opens and how far it can be resized in a host: within the user area of the display it
// is on (the screen without menu bar, dock or taskbar), leaving room for the frame the host draws around it
// (title bar, plugin header). The standalone application sizes its own window and does not use this.
#pragma once
#include <juce_graphics/juce_graphics.h>

namespace vm::ui
{
struct EditorSize
{
    /** Smallest size the layout works at, and the size a new editor would like to open with. */
    static constexpr int minWidth = 1040, minHeight = 620;
    static constexpr int preferredWidth = 1280, preferredHeight = 800;
    /** Room for the host's window frame around the editor: Logic's plugin header is about 80 points tall. */
    static constexpr int hostFrameWidth = 16, hostFrameHeight = 96;
    /** A new editor takes at most this part of the free room, so the host can place it without running off screen. */
    static constexpr float defaultShare = 0.8f;

    int minW = minWidth, minH = minHeight, maxW = 16000, maxH = 10000;

    /** Limits for a display with this user area; the minimum gives way on a display too small for it. */
    static EditorSize forDisplay (juce::Rectangle<int> userArea);
    /** The size to open with: the remembered size if there is one, else a default; both within the limits. */
    juce::Point<int> openingSize (bool remembered, juce::Point<int> rememberedSize) const;
    /** A size limited to min..max. */
    juce::Point<int> clamp (juce::Point<int>) const;
};
} // namespace vm::ui
