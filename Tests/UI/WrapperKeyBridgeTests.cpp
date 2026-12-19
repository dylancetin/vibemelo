// R2-03: key presses that reach the plugin wrapper's top-level component without passing through the editor (no
// component has JUCE's keyboard focus) are offered to the editor instead of going on to the host; the key log.
#include "TestKit.h"
#include "UI/Shell/CommandInfo.h"
#include "UI/Shell/KeyFocusLog.h"
#include "UI/Shell/KeyRouting.h"
#include "UI/Shell/NativeFocus.h"

using namespace vm::ui;
using juce::KeyPress;

namespace
{
/** Records the keys it is offered; uses those `wanted` says it uses. */
struct KeyTarget : juce::Component
{
    std::function<bool (const KeyPress&)> wanted = [] (const KeyPress&) { return false; };
    std::vector<int> seen;
    bool keyPressed (const KeyPress& k) override
    {
        seen.push_back (k.getKeyCode());
        return wanted (k);
    }
};

struct Inner : juce::Component
{
};

/** The wrapper's window (AU EditorCompHolder) > the editor > the note canvas. */
struct Wrapper
{
    juce::ScopedJuceInitialiser_GUI gui;
    KeyTarget holder, editor, canvas;
    Wrapper()
    {
        holder.addAndMakeVisible (editor);
        editor.addAndMakeVisible (canvas);
    }
};
} // namespace

VM_TEST ("dispatchKey offers a key from the start up to the editor and no further")
{
    Wrapper w;
    w.editor.wanted = [] (const KeyPress& k) { return k.getKeyCode() == KeyPress::deleteKey; };
    CHECK (dispatchKey (&w.canvas, w.editor, KeyPress (KeyPress::deleteKey)));
    CHECK ((w.canvas.seen == std::vector<int> { KeyPress::deleteKey }) && (w.editor.seen == std::vector<int> { KeyPress::deleteKey }));

    CHECK (! dispatchKey (&w.canvas, w.editor, KeyPress ('q')));
    CHECK (w.holder.seen.empty()); // the wrapper is the host's side: never offered

    w.canvas.wanted = [] (const KeyPress&) { return true; };
    w.editor.seen.clear();
    CHECK (dispatchKey (&w.canvas, w.editor, KeyPress (KeyPress::upKey)));
    CHECK (w.editor.seen.empty()); // used by the canvas: stops there
}

VM_TEST ("dispatchKey ignores a start outside the editor")
{
    Wrapper w;
    KeyTarget outside;
    CHECK (! dispatchKey (&outside, w.editor, KeyPress (KeyPress::deleteKey)));
    CHECK (! dispatchKey (&w.holder, w.editor, KeyPress (KeyPress::deleteKey)));
    CHECK (! dispatchKey (nullptr, w.editor, KeyPress (KeyPress::deleteKey)));
    CHECK (outside.seen.empty() && w.holder.seen.empty() && w.editor.seen.empty());
}

VM_TEST ("A stray key at the wrapper goes to the editor, which keeps its keys and leaves the rest to the host (R2-03, R1-13)")
{
    Wrapper w;
    // the editor as the plugin has it: Delete with nothing to delete still belongs to it, and so does a tool's digit
    // (in Logic the digits never get here: Logic takes them first); a key no command is bound to is the host's
    Commands commands;
    commands.set (Command::Delete, [] {}, [] { return false; });
    commands.set (Command::ToolPitchDrift, [] {});
    w.editor.wanted = [&commands] (const KeyPress& k) { return editorOwnsKey (k, commands); };

    WrapperKeyBridge bridge (w.editor, [&w] (const KeyPress& k) { return dispatchKey (&w.canvas, w.editor, k); });
    bridge.editorHasFocus = [] { return false; };       // nothing has JUCE's focus: JUCE gives the key to the wrapper
    bridge.viewIsFirstResponder = [] { return true; };  // the OS sent the key to the editor's view
    bridge.attach();
    CHECK (bridge.attachedTo() == &w.holder);

    CHECK (bridge.keyPressed (KeyPress (KeyPress::deleteKey), &w.holder));    // kept: Logic must not delete its region
    CHECK (bridge.keyPressed (KeyPress (KeyPress::backspaceKey), &w.holder));
    CHECK (bridge.keyPressed (KeyPress (KeyPress::upKey), &w.holder));
    CHECK (bridge.keyPressed (KeyPress ('4'), &w.holder));                     // the Pitch Drift tool's key
    CHECK (! bridge.keyPressed (KeyPress ('q'), &w.holder));                   // bound to nothing: on to the host
    CHECK (w.canvas.seen.size() == 5); // the canvas (where the focus was) is asked first
}

VM_TEST ("A stray key is left alone while another view is the window's first responder, e.g. a host's text field")
{
    Wrapper w;
    Commands commands;
    commands.set (Command::Delete, [] {}, [] { return true; });
    commands.set (Command::Undo, [] {}, [] { return true; });
    w.editor.wanted = [&commands] (const KeyPress& k) { return editorOwnsKey (k, commands); };

    int routed = 0;
    WrapperKeyBridge bridge (w.editor, [&] (const KeyPress& k) { ++routed; return dispatchKey (&w.canvas, w.editor, k); });
    bridge.editorHasFocus = [] { return false; };
    bool firstResponder = false; // macOS offered the key to every view through performKeyEquivalent:
    bridge.viewIsFirstResponder = [&firstResponder] { return firstResponder; };
    bridge.attach();

    // keys the editor owns: they still go to the host's field
    for (const auto& key : { KeyPress (KeyPress::leftKey), KeyPress (KeyPress::homeKey), KeyPress (KeyPress::deleteKey),
                             KeyPress (KeyPress::backspaceKey), KeyPress ('z', juce::ModifierKeys::commandModifier, 0) })
        CHECK (! bridge.keyPressed (key, &w.holder));
    CHECK (routed == 0 && w.canvas.seen.empty() && w.editor.seen.empty());

    firstResponder = true; // the user clicked the editor again: its view is the first responder
    CHECK (bridge.keyPressed (KeyPress (KeyPress::leftKey), &w.holder));
    CHECK (routed == 1);
}

VM_TEST ("By default a stray key is left alone while the editor has no native view")
{
    Wrapper w; // components on no desktop: no peer, no first responder
    w.editor.wanted = [] (const KeyPress&) { return true; };
    CHECK (! nativefocus::viewIsFirstResponder (w.editor));
    CHECK (! nativefocus::viewReceivesKeys (w.editor));
    CHECK (nativefocus::buildInfo().startsWith ("built with"));

    int routed = 0;
    WrapperKeyBridge bridge (w.editor, [&routed] (const KeyPress&) { ++routed; return true; });
    bridge.editorHasFocus = [] { return false; };
    bridge.attach();
    CHECK (! bridge.keyPressed (KeyPress (KeyPress::deleteKey), &w.holder));
    CHECK (routed == 0);
}

VM_TEST ("A key that came through the editor is not offered to it again")
{
    Wrapper w;
    int routed = 0;
    WrapperKeyBridge bridge (w.editor, [&routed] (const KeyPress&) { ++routed; return true; });
    bridge.editorHasFocus = [] { return true; }; // the editor saw the key and left it for the host (e.g. Space)
    bridge.attach();
    CHECK (! bridge.keyPressed (KeyPress (KeyPress::spaceKey), &w.holder));
    CHECK (routed == 0);
}

VM_TEST ("The bridge follows the editor's top-level component and survives it")
{
    juce::ScopedJuceInitialiser_GUI gui;
    KeyTarget editor;
    int routed = 0;
    WrapperKeyBridge bridge (editor, [&routed] (const KeyPress&) { ++routed; return true; });
    bridge.attach();
    CHECK (bridge.attachedTo() == nullptr); // the editor is the top level itself: JUCE gives it stray keys anyway
    {
        KeyTarget holder;
        holder.addAndMakeVisible (editor);
        bridge.attach();
        CHECK (bridge.attachedTo() == &holder);
        holder.removeChildComponent (&editor);
    }
    CHECK (bridge.attachedTo() == nullptr); // deleted: no dangling listener
    bridge.attach();
    CHECK (bridge.attachedTo() == nullptr);
}

VM_TEST ("The key log is silent until keys.enable exists, then writes keys.log")
{
    const auto dir = juce::File::createTempFile ("vm-keylog");
    CHECK (dir.createDirectory().wasOk());
    keylog::setFolderForTesting (dir);
    const auto log = dir.getChildFile ("keys.log");

    CHECK (! keylog::refresh());
    keylog::write ("not written");
    CHECK (! log.exists());

    CHECK (dir.getChildFile ("keys.enable").create().wasOk());
    CHECK (keylog::refresh() && keylog::enabled());
    keylog::write ("first line");
    keylog::write ("second line");
    const auto lines = juce::StringArray::fromLines (log.loadFileAsString().trimEnd());
    CHECK (lines.size() == 2 && lines[0].endsWith ("  first line") && lines[1].endsWith ("  second line"));

    CHECK (dir.getChildFile ("keys.enable").deleteFile());
    CHECK (! keylog::refresh());
    keylog::write ("not written either");
    CHECK (juce::StringArray::fromLines (log.loadFileAsString().trimEnd()).size() == 2);

    keylog::setFolderForTesting ({});
    keylog::refresh();
    dir.deleteRecursively();
}

VM_TEST ("The key log names a component by its class and its parents")
{
    juce::ScopedJuceInitialiser_GUI gui;
    KeyTarget outer;
    Inner inner;
    outer.addAndMakeVisible (inner);
    CHECK (keylog::describe (&inner) == "Inner < KeyTarget");
    CHECK (keylog::describe (&inner, 1) == "Inner < ...");
    CHECK (keylog::describe (static_cast<const juce::Component*> (nullptr)) == "none");
    CHECK (keylog::describe (KeyPress (KeyPress::deleteKey)).contains ("code " + juce::String (KeyPress::deleteKey)));
}
