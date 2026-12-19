// Key presses that reach a plugin wrapper's window without passing through the editor (R2-03).
//
// JUCE hands a key press to the component that has the keyboard focus and then to its parents. In a plugin the
// editor is a child of the wrapper's own top-level component (the AU's EditorCompHolder, the VST3 content
// wrapper). When no component has the focus, for example after the host window resigned key status (JUCE then
// clears the focus) and the user did not click a component that takes it, JUCE gives the key to that top-level
// component: the editor never sees it, nobody uses it, and the wrapper passes it on to the host. In Logic that
// sends every key to Logic: Delete deletes the selected region, the arrows move Logic's selection.
//
// WrapperKeyBridge listens to the wrapper's top-level component and offers such a stray key to the editor.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace vm::ui
{
/** Offers a key press to `start` and its parents up to and including `last` (keyPressed only, the way JUCE does it
    for the focused component), stopping at the first that uses it. False if none did or start is not `last` or
    inside it. */
bool dispatchKey (juce::Component* start, juce::Component& last, const juce::KeyPress&);

class WrapperKeyBridge final : public juce::KeyListener
{
public:
    /** route: offers a stray key to the editor; returns true if the editor used it. */
    WrapperKeyBridge (juce::Component& editor, std::function<bool (const juce::KeyPress&)> route);
    ~WrapperKeyBridge() override;

    /** Listens to the editor's top-level component, or to nothing if the editor is the top-level component itself
        (then JUCE gives it the stray keys anyway). Call whenever the editor's parents change. */
    void attach();
    juce::Component* attachedTo() const { return top.getComponent(); }

    /** A key at the top-level component: the editor's if it did not come through the editor (the editor has no
        focus) and no dialog is in front; otherwise left alone, so a key the editor declined goes on to the host. */
    bool keyPressed (const juce::KeyPress&, juce::Component* origin) override;

    /** Tests only: how the bridge tells whether the key came through the editor. Default: the editor or one of its
        children has the keyboard focus. */
    std::function<bool()> editorHasFocus;

private:
    void detach();
    juce::Component& editor;
    std::function<bool (const juce::KeyPress&)> route;
    juce::Component::SafePointer<juce::Component> top;
};
} // namespace vm::ui
