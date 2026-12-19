// R4-KEYS: when the editor tries to win the host's keyboard focus back (Logic with an out-of-process AU keeps every
// key from an editor opened while Logic was active), and that it leaves working keys alone.
#include "TestKit.h"
#include "UI/Shell/KeyFocusRescue.h"
#include "UI/Shell/NativeFocus.h"

using namespace vm::ui;
using Step = KeyFocusRescue::Step;

namespace
{
/** A click at t, then a key at t + 1 that never reaches us, polled at t + 2. Returns the step of the next click. */
Step missThenClick (KeyFocusRescue& r, double t)
{
    r.systemKeyDown (t + 1.0, t + 2.0);
    return r.click (t + 3.0, t + 1.0);
}
} // namespace

VM_TEST ("keys that reach the editor: no step, ever")
{
    KeyFocusRescue r;
    CHECK (r.click (10.0, 5.0) == Step::none); // first click: nothing to judge yet
    r.keyReceived (11.0, true);
    r.systemKeyDown (11.0, 12.0);
    CHECK (r.confirmed());
    CHECK (! r.hasMissedKey());
    CHECK (r.click (13.0, 11.0) == Step::none);
    // even a later key elsewhere (e.g. typed into another app) changes nothing: keys work for this editor
    r.systemKeyDown (14.0, 15.0);
    CHECK (r.click (16.0, 14.0) == Step::none);
    CHECK (r.stepsTaken() == 0);
}

VM_TEST ("clicks without keys: no step")
{
    KeyFocusRescue r;
    CHECK (r.click (1.0, -1.0) == Step::none);
    CHECK (r.click (2.0, -1.0) == Step::none);
    CHECK (r.click (3.0, 0.5) == Step::none); // the last key was before the first click
    CHECK (r.stepsTaken() == 0);
}

VM_TEST ("a key that went elsewhere after a click: each further miss takes the next step, then the hint once")
{
    KeyFocusRescue r;
    CHECK (r.click (10.0, -1.0) == Step::none);
    CHECK (missThenClick (r, 10.0) == Step::refreshResponder);
    CHECK (missThenClick (r, 20.0) == Step::resignAndMakeKey);
    CHECK (missThenClick (r, 30.0) == Step::activationCycle);
    CHECK (missThenClick (r, 40.0) == Step::showHint);
    CHECK (r.hintShown());
    CHECK (missThenClick (r, 50.0) == Step::none); // the hint only once
    CHECK (r.stepsTaken() == KeyFocusRescue::stepCount);
}

VM_TEST ("a click without a missed key in between takes no step")
{
    KeyFocusRescue r;
    r.click (10.0, -1.0);
    CHECK (missThenClick (r, 10.0) == Step::refreshResponder);
    CHECK (r.click (20.0, 11.0) == Step::none); // the last key is the one already counted
    CHECK (r.stepsTaken() == 1);
}

VM_TEST ("the click itself judges a key the poll has not seen yet")
{
    KeyFocusRescue r;
    r.click (10.0, -1.0);
    r.systemKeyDown (10.9, 11.0); // too fresh for the poll: our own event may still be queued
    CHECK (! r.hasMissedKey());
    CHECK (r.click (11.2, 10.9) == Step::refreshResponder);
}

VM_TEST ("once a step worked, keys reach the editor and nothing more happens")
{
    KeyFocusRescue r;
    r.click (10.0, -1.0);
    CHECK (missThenClick (r, 10.0) == Step::refreshResponder);
    CHECK (missThenClick (r, 20.0) == Step::resignAndMakeKey);
    r.keyReceived (24.0, true);
    CHECK (r.confirmed());
    r.systemKeyDown (25.0, 26.0);
    CHECK (r.click (27.0, 25.0) == Step::none);
    CHECK (r.stepsTaken() == 2);
}

VM_TEST ("our own keys are no miss, also in one of our popups; a popup key does not prove the editor gets keys")
{
    KeyFocusRescue r;
    r.click (10.0, -1.0);
    r.keyReceived (11.0, false);           // a key in our popup menu
    r.systemKeyDown (11.05, 12.0);         // the same key, read from the system's clock
    CHECK (! r.hasMissedKey());
    CHECK (! r.confirmed());
    CHECK (r.click (13.0, 11.05) == Step::none);
    // a key the poll counted as missed that turns up after all
    r.systemKeyDown (14.0, 14.4);
    CHECK (r.hasMissedKey());
    r.keyReceived (14.0, false);
    CHECK (! r.hasMissedKey());
    CHECK (r.click (15.0, 14.0) == Step::none);
}

VM_TEST ("a click outside the editor: keys after it were meant for the host, keys before it still count")
{
    KeyFocusRescue r;
    r.mouseReceived (10.0);
    r.click (10.1, -1.0);
    r.systemMouseDown (10.0, 10.5);         // our own click: no leaving
    r.systemMouseDown (12.0, 12.5);         // a click into Logic's arrange window
    r.systemKeyDown (13.0, 13.5);           // typed into Logic
    CHECK (! r.hasMissedKey());
    r.mouseReceived (14.0);
    CHECK (r.click (14.1, 13.0) == Step::none);

    // a key that went elsewhere before the user clicked away is still a miss
    r.systemKeyDown (15.0, 15.5);
    r.systemMouseDown (16.0, 16.5);
    r.systemKeyDown (17.0, 17.5);
    r.mouseReceived (18.0);
    CHECK (r.click (18.1, 17.0) == Step::refreshResponder);
}

VM_TEST ("the editor's window resigning key closes the watch, except right after a step of our own")
{
    KeyFocusRescue r;
    r.click (10.0, -1.0);
    r.focusLeft (11.0);                     // e.g. Cmd-Tab to another app
    CHECK (r.click (13.0, 12.0) == Step::none);

    CHECK (missThenClick (r, 13.0) == Step::refreshResponder); // step at 16.0
    r.focusLeft (16.5);                     // our own step moved the key status: still watching
    r.systemKeyDown (17.0, 17.5);
    CHECK (r.click (18.0, 17.0) == Step::resignAndMakeKey);
}

VM_TEST ("FocusRescue does nothing away from macOS")
{
   #if ! JUCE_MAC
    juce::ScopedJuceInitialiser_GUI gui;
    juce::Component editor;
    nativefocus::FocusRescue rescue (editor);
    CHECK (rescue.afterClick() == Step::none);
    CHECK (rescue.afterClick() == Step::none);
   #endif
}
