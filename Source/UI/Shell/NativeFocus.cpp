// Windows and Linux. The macOS version is NativeFocus.mm.
#include "NativeFocus.h"

#if ! JUCE_MAC
namespace vm::ui::nativefocus
{
bool viewReceivesKeys (juce::Component& c)
{
    auto* peer = c.getPeer();
    return peer != nullptr && peer->isFocused();
}

juce::String describe (juce::Component& c)
{
    auto* peer = c.getPeer();
    if (peer == nullptr) return "no peer";
    return juce::String ("peer focused ") + (peer->isFocused() ? "yes" : "no") + ", app foreground "
           + (juce::Process::isForegroundProcess() ? "yes" : "no");
}
} // namespace vm::ui::nativefocus
#endif
