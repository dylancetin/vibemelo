// What the operating system thinks about a component's keyboard focus, as opposed to JUCE's own idea of it.
// On macOS key presses go to the first responder of the key window; JUCE's keyboard focus only decides where they
// go after that. The two can disagree (JUCE keeps a component focused while another view became the first
// responder), and then the editor never sees a key (R2-03).
// macOS: NativeFocusMac.mm. Windows and Linux: NativeFocusOther.cpp.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace vm::ui::nativefocus
{
/** True if key presses for the component's window go to the component's native view: on macOS the view is the
    first responder of a key window; elsewhere JUCE's peer has the focus. False if it has no native view. */
bool viewReceivesKeys (juce::Component&);

/** True if the OS sends the window's key presses to the component's native view, or to a view inside it, whether or
    not the window is the key window: on macOS the first responder of the view's window is the view or one of its
    subviews; elsewhere JUCE's peer has the OS focus. False if it has no native view.
    A key that arrives while this is false was meant for another view of the window (e.g. a host's text field: macOS
    offers special keys to every view through performKeyEquivalent: before the first responder gets them). */
bool viewIsFirstResponder (juce::Component&);

/** The native focus state for the key log: window, key status, first responder, active application. */
juce::String describe (juce::Component&);

/** How the plugin was built, for the key log: on macOS the SDK (__MAC_OS_X_VERSION_MAX_ALLOWED), the deployment
    target (__MAC_OS_X_VERSION_MIN_REQUIRED) and the compiler; elsewhere the compiler. */
juce::String buildInfo();
} // namespace vm::ui::nativefocus
