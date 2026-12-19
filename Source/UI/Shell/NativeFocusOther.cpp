// Windows and Linux. The macOS version is NativeFocusMac.mm.
#include "NativeFocus.h"

#if ! JUCE_MAC
namespace vm::ui::nativefocus
{
bool viewReceivesKeys (juce::Component& c)
{
    auto* peer = c.getPeer();
    return peer != nullptr && peer->isFocused();
}

// Windows (GetFocus() == the peer's HWND) and X11 (the input focus is the peer's window) send keys only to the window
// with the OS focus, so a key at the peer while it is not focused is not ours.
bool viewIsFirstResponder (juce::Component& c) { return viewReceivesKeys (c); }

juce::String describe (juce::Component& c)
{
    auto* peer = c.getPeer();
    if (peer == nullptr) return "no peer";
    return juce::String ("peer focused ") + (peer->isFocused() ? "yes" : "no") + ", app foreground "
           + (juce::Process::isForegroundProcess() ? "yes" : "no");
}

juce::String buildInfo()
{
   #if defined(__clang__)
    return "built with clang " __clang_version__;
   #elif defined(__GNUC__)
    return "built with gcc " __VERSION__;
   #elif defined(_MSC_FULL_VER)
    return "built with MSVC " + juce::String (_MSC_FULL_VER);
   #else
    return "built with an unknown compiler";
   #endif
}

// Only an out-of-process macOS host (Logic) keeps the keys from a view that thinks it has them.
struct FocusRescue::Impl
{
};
FocusRescue::FocusRescue (juce::Component&, const juce::String&) {}
FocusRescue::~FocusRescue() = default;
KeyFocusRescue::Step FocusRescue::afterClick (bool) { return KeyFocusRescue::Step::none; }
} // namespace vm::ui::nativefocus
#endif
