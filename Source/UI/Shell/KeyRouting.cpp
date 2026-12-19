#include "KeyRouting.h"

namespace vm::ui
{
bool dispatchKey (juce::Component* start, juce::Component& last, const juce::KeyPress& key)
{
    if (start == nullptr || (start != &last && ! last.isParentOf (start))) return false;
    for (juce::Component* c = start; c != nullptr; c = c->getParentComponent())
    {
        const juce::Component::SafePointer<juce::Component> lastAlive (&last);
        if (c->keyPressed (key)) return true;
        if (c == &last || lastAlive == nullptr) break; // (a key may close the editor)
    }
    return false;
}

WrapperKeyBridge::WrapperKeyBridge (juce::Component& e, std::function<bool (const juce::KeyPress&)> r) : editor (e), route (std::move (r))
{
    editorHasFocus = [this] { return editor.hasKeyboardFocus (true); };
}

WrapperKeyBridge::~WrapperKeyBridge() { detach(); }

void WrapperKeyBridge::detach()
{
    if (auto* t = top.getComponent()) t->removeKeyListener (this);
    top = nullptr;
}

void WrapperKeyBridge::attach()
{
    auto* wanted = editor.getTopLevelComponent();
    if (wanted == &editor) wanted = nullptr;
    if (wanted == top.getComponent()) return;
    detach();
    if (wanted != nullptr)
    {
        wanted->addKeyListener (this);
        top = wanted;
    }
}

bool WrapperKeyBridge::keyPressed (const juce::KeyPress& key, juce::Component*)
{
    if (route == nullptr || editorHasFocus()) return false; // it came through the editor, which left it for the host
    if (editor.isCurrentlyBlockedByAnotherModalComponent()) return false;
    return route (key);
}
} // namespace vm::ui
