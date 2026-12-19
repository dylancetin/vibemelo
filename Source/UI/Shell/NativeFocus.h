// What the operating system thinks about a component's keyboard focus, as opposed to JUCE's own idea of it.
// On macOS key presses go to the first responder of the key window; JUCE's keyboard focus only decides where they
// go after that. The two can disagree (JUCE keeps a component focused while another view became the first
// responder), and then the editor never sees a key (R2-03).
// macOS: NativeFocusMac.mm. Windows and Linux: NativeFocusOther.cpp.
#pragma once
#include "UI/Shell/KeyFocusRescue.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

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

/** R4-KEYS: true if `clicked` (or a parent of it inside `editor`) is a control whose click may open a window or
    edit text: a button, a combo box, a label or a text editor. The focus rescue leaves such clicks alone. */
inline bool isControlClick (const juce::Component* clicked, const juce::Component& editor)
{
    for (auto* c = clicked; c != nullptr && c != &editor; c = c->getParentComponent())
        if (dynamic_cast<const juce::Button*> (c) != nullptr || dynamic_cast<const juce::ComboBox*> (c) != nullptr
            || dynamic_cast<const juce::Label*> (c) != nullptr || dynamic_cast<const juce::TextEditor*> (c) != nullptr)
            return true;
    return false;
}

/**
    R4-KEYS: wins the host's keyboard focus back for an editor whose keys go to another application (Logic with an
    out-of-process AU, see KeyFocusRescue.h). Create it only where rescueApplies() says so. macOS watches the keys
    its process receives, the system's last key and mouse times and application switches; after a click into the
    editor that followed a key that went to Logic it takes the next step of KeyFocusRescue and logs it to the key
    log. A no-op while keys reach the editor, and on Windows and Linux.
*/
class FocusRescue
{
public:
    /** `hostId`: the host's bundle identifier as the AU wrapper reported it (may be empty). */
    FocusRescue (juce::Component& editor, const juce::String& hostId);
    ~FocusRescue();

    /** After a click into the editor ended; `onControl`: see isControlClick. Does nothing while the editor's window
        is not the key window or a dialog, file chooser or menu of ours is open. Returns the step it took: showHint
        means every step failed and the caller should tell the user (once per editor). */
    KeyFocusRescue::Step afterClick (bool onControl);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace vm::ui::nativefocus
