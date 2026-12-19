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
Step missThenClick (KeyFocusRescue& r, double t, const KeyFocusRescue::Click& c = {})
{
    r.systemKeyDown (t + 1.0, t + 2.0);
    return r.click (t + 3.0, c);
}

KeyFocusRescue::Click withDialog() { KeyFocusRescue::Click c; c.dialogOpen = true; return c; }
KeyFocusRescue::Click notKey() { KeyFocusRescue::Click c; c.editorWindowIsKey = false; return c; }
KeyFocusRescue::Click onControl() { KeyFocusRescue::Click c; c.onControl = true; return c; }
KeyFocusRescue::Click hostBehind() { KeyFocusRescue::Click c; c.hostFrontmost = false; return c; }
} // namespace

VM_TEST ("only an AU editor in Logic's out-of-process service gets the rescue")
{
    CHECK (rescueApplies (true, true, "AUHostingService"));
    CHECK (rescueApplies (true, true, "AUHostingServiceXPC_arrow"));
    CHECK (rescueApplies (true, true, "AUHostingService (Logic Pro)"));
    CHECK (rescueApplies (true, true, "com.apple.audio.ComponentHelper"));
    CHECK (! rescueApplies (true, true, "Logic Pro"));   // in Logic's own process the keys come the normal way
    CHECK (! rescueApplies (true, true, "Logic Pro X"));
    CHECK (! rescueApplies (true, false, "AUHostingService")); // another AU host (GarageBand, MainStage, ...)
    CHECK (! rescueApplies (true, false, "REAPER"));
    CHECK (! rescueApplies (false, true, "AUHostingService")); // VST3 or Standalone
    CHECK (! rescueApplies (false, false, "Cubase 14"));
    CHECK (! rescueApplies (true, true, ""));               // unknown process: leave it alone
}

VM_TEST ("step 3 cycles only Logic (or the host the wrapper reported)")
{
    CHECK (isRescueHost ("com.apple.logic10", ""));
    CHECK (isRescueHost ("com.apple.logic.pro", "com.apple.logic.pro"));
    CHECK (isRescueHost ("COM.APPLE.LOGIC10", ""));
    CHECK (isRescueHost ("com.example.host", "com.example.host"));
    CHECK (! isRescueHost ("com.apple.finder", "com.apple.logic.pro"));
    CHECK (! isRescueHost ("com.apple.Spotlight", ""));
    CHECK (! isRescueHost ("com.example.hostx", "com.example.host"));
    CHECK (! isRescueHost ("", "")); // no bundle identifier
}

VM_TEST ("keys that reach the editor: no step, ever")
{
    KeyFocusRescue r;
    CHECK (r.click (10.0) == Step::none); // first click: nothing to judge yet
    r.keyReceived (11.0, true);
    r.systemKeyDown (11.0, 12.0);
    CHECK (r.confirmed());
    CHECK (! r.hasMissedKey());
    CHECK (r.click (13.0) == Step::none);
    // even a later key elsewhere (e.g. typed into another app) changes nothing: keys work for this editor
    r.systemKeyDown (14.0, 15.0);
    CHECK (r.click (16.0) == Step::none);
    CHECK (r.stepsTaken() == 0);
}

VM_TEST ("clicks without keys: no step")
{
    KeyFocusRescue r;
    r.systemKeyDown (0.5, 0.9); // before the first click
    CHECK (r.click (1.0) == Step::none);
    CHECK (r.click (2.0) == Step::none);
    r.systemKeyDown (0.5, 2.5);
    CHECK (r.click (3.0) == Step::none);
    CHECK (r.stepsTaken() == 0);
}

VM_TEST ("a key that went elsewhere after a click: each further miss takes the next step, then the hint once")
{
    KeyFocusRescue r;
    CHECK (r.click (10.0) == Step::none);
    CHECK (missThenClick (r, 10.0) == Step::refreshResponder);
    CHECK (missThenClick (r, 20.0) == Step::orderFrontAndMakeKey);
    CHECK (missThenClick (r, 30.0) == Step::activationCycle);
    CHECK (missThenClick (r, 40.0) == Step::showHint);
    CHECK (r.hintShown());
    CHECK (missThenClick (r, 50.0) == Step::none); // the hint only once
    CHECK (r.stepsTaken() == KeyFocusRescue::stepCount);
}

VM_TEST ("a click without a missed key in between takes no step; a judged key counts once")
{
    KeyFocusRescue r;
    r.click (10.0);
    CHECK (missThenClick (r, 10.0) == Step::refreshResponder);
    r.systemKeyDown (11.0, 13.5); // the poll reads the same latest key again
    CHECK (! r.hasMissedKey());
    CHECK (r.click (20.0) == Step::none);
    CHECK (r.stepsTaken() == 1);
}

VM_TEST ("a key too young for the poll is not judged by the click; the poll judges it later")
{
    KeyFocusRescue r;
    r.click (10.0);
    r.systemKeyDown (10.9, 11.0); // too fresh: our own event may still be queued
    CHECK (! r.hasMissedKey());
    CHECK (r.click (11.2) == Step::none);
    r.systemKeyDown (10.9, 11.3); // now old enough, and still inside the watch
    CHECK (r.hasMissedKey());
    CHECK (r.click (12.0) == Step::refreshResponder);
}

VM_TEST ("once a step worked, keys reach the editor and nothing more happens")
{
    KeyFocusRescue r;
    r.click (10.0);
    CHECK (missThenClick (r, 10.0) == Step::refreshResponder);
    CHECK (missThenClick (r, 20.0) == Step::orderFrontAndMakeKey);
    r.keyReceived (24.0, true);
    CHECK (r.confirmed());
    r.systemKeyDown (25.0, 26.0);
    CHECK (r.click (27.0) == Step::none);
    CHECK (r.stepsTaken() == 2);
}

VM_TEST ("our own keys are no miss, also in one of our popups; a popup key does not prove the editor gets keys")
{
    KeyFocusRescue r;
    r.click (10.0);
    r.keyReceived (11.0, false);   // a key in our popup menu
    r.systemKeyDown (11.05, 12.0); // the same key, read from the system's clock
    CHECK (! r.hasMissedKey());
    CHECK (! r.confirmed());
    CHECK (r.click (13.0) == Step::none);
    // a key the poll counted as missed that turns up after all
    r.systemKeyDown (14.0, 14.4);
    CHECK (r.hasMissedKey());
    r.keyReceived (14.0, false);
    CHECK (! r.hasMissedKey());
    CHECK (r.click (15.0) == Step::none);
}

VM_TEST ("a click outside the editor: keys after it were meant for the host, keys before it still count")
{
    KeyFocusRescue r;
    r.mouseReceived (10.0);
    r.click (10.1);
    r.systemMouseDown (10.0, 10.5); // our own click: no leaving
    r.systemMouseDown (12.0, 12.5); // a click into Logic's arrange window
    r.systemKeyDown (13.0, 13.5);   // typed into Logic
    CHECK (! r.hasMissedKey());
    r.mouseReceived (14.0);
    CHECK (r.click (14.1) == Step::none);

    // a key that went elsewhere before the user clicked away is still a miss
    r.systemKeyDown (15.0, 15.5);
    r.systemMouseDown (16.0, 16.5);
    r.systemKeyDown (17.0, 17.5);
    r.mouseReceived (18.0);
    CHECK (r.click (18.1) == Step::refreshResponder);
}

// review item 6
VM_TEST ("a quick click into Logic, a Logic key command and a click back into the editor: no miss")
{
    KeyFocusRescue r;
    r.mouseReceived (10.0);
    r.click (10.05);
    r.systemMouseDown (10.0, 10.1);
    r.systemKeyDown (-1.0, 10.1);
    // 11.0 click on Logic's track header, 11.1 a Logic key command, 11.3 click back into the grid; polls every 0.1 s
    for (double now = 10.2; now < 11.25; now += KeyFocusRescue::pollInterval)
    {
        const double mouse = now >= 11.0 ? 11.0 : 10.0;
        const double key = now >= 11.1 ? 11.1 : -1.0;
        r.systemMouseDown (mouse, now);
        r.systemKeyDown (key, now);
    }
    r.mouseReceived (11.3);
    CHECK (r.click (11.35) == Step::none);
    for (double now = 11.4; now < 12.0; now += KeyFocusRescue::pollInterval)
    {
        r.systemMouseDown (11.3, now);
        r.systemKeyDown (11.1, now); // old enough now, but after the click into Logic
    }
    CHECK (! r.hasMissedKey());
    r.mouseReceived (12.0);
    CHECK (r.click (12.05) == Step::none);
    CHECK (r.stepsTaken() == 0);

    // a real miss judged only after a quick second click into the editor still counts once
    r.systemKeyDown (12.5, 12.6);  // too young
    r.mouseReceived (12.6);
    CHECK (r.click (12.65) == Step::none);
    r.systemMouseDown (12.6, 12.9);
    r.systemKeyDown (12.5, 12.9);
    CHECK (r.hasMissedKey());
    CHECK (r.click (13.5) == Step::refreshResponder);
}

VM_TEST ("a missed key judged after the user left and came back still counts (the previous watch)")
{
    KeyFocusRescue r;
    r.mouseReceived (10.0);
    r.click (10.05);
    r.systemKeyDown (11.0, 11.1);   // a key that goes to Logic, too young to judge
    r.systemMouseDown (11.2, 11.35); // then a click into Logic
    r.mouseReceived (11.4);
    CHECK (r.click (11.45) == Step::none); // back into the editor: a new watch
    r.systemMouseDown (11.4, 11.5);
    r.systemKeyDown (11.0, 11.5);   // judged now: it was inside the previous watch
    CHECK (r.hasMissedKey());
    CHECK (r.click (12.0) == Step::refreshResponder);
}

// review item 7
VM_TEST ("the window resigning key closes the watch except right after a step; a click elsewhere always does")
{
    KeyFocusRescue r;
    r.click (10.0);
    r.windowResigned (11.0);
    r.systemKeyDown (12.0, 12.5);
    CHECK (r.click (13.0) == Step::none);

    CHECK (missThenClick (r, 13.0) == Step::refreshResponder); // step at 16.0
    r.windowResigned (16.5);       // our own step moved the key status: still watching
    r.systemKeyDown (17.0, 17.5);
    CHECK (r.click (18.0) == Step::orderFrontAndMakeKey);       // step at 18.0, quiet until 19.5

    r.systemMouseDown (18.5, 18.7); // the user clicks into Logic right after the step
    r.systemKeyDown (18.8, 19.2);   // and types there
    CHECK (! r.hasMissedKey());
    CHECK (r.click (19.3) == Step::none);
    CHECK (r.stepsTaken() == 2);
}

// review item 3
VM_TEST ("a dialog, menu or another key window of ours: no step and nothing used up")
{
    KeyFocusRescue r;
    r.click (10.0);
    r.systemKeyDown (11.0, 12.0);
    CHECK (r.hasMissedKey());
    CHECK (r.click (13.0, withDialog()) == Step::none); // e.g. Import just opened a file chooser
    CHECK (r.click (13.5, notKey()) == Step::none);     // a panel of ours is key
    CHECK (r.click (14.0, onControl()) == Step::none);  // a button or text field
    CHECK (r.hasMissedKey());
    CHECK (r.stepsTaken() == 0);
    CHECK (r.click (15.0) == Step::refreshResponder);   // the next plain click on the canvas
}

// review item 4
VM_TEST ("another application becoming active drops a pending miss: Cmd-Tab, Spotlight, typing in another app")
{
    KeyFocusRescue r;
    r.click (10.0);
    r.systemKeyDown (11.0, 11.5); // a key that went elsewhere, judged
    CHECK (r.hasMissedKey());
    r.otherAppActivated (12.0);
    CHECK (! r.hasMissedKey());
    CHECK (r.click (13.0) == Step::none);

    // the Tab of Cmd-Tab goes down before the switch and is judged only after it
    r.systemKeyDown (14.0, 14.1);  // too young
    r.otherAppActivated (14.05);   // Finder became active
    r.systemKeyDown (14.0, 14.4);
    r.systemKeyDown (15.0, 15.5);  // typed into Finder
    CHECK (! r.hasMissedKey());
    r.otherAppActivated (16.0);    // back to Logic (the cure)
    CHECK (r.click (16.5) == Step::none);
    CHECK (r.stepsTaken() == 0);

    // keys typed while another application is frontmost (no switch seen yet): not judged
    r.systemKeyDown (17.0, 17.5, false);
    CHECK (! r.hasMissedKey());
}

// review item 5
VM_TEST ("no step while the host is not the frontmost application; that click uses the miss up")
{
    KeyFocusRescue r;
    r.click (10.0);
    CHECK (missThenClick (r, 10.0, hostBehind()) == Step::none);
    CHECK (r.stepsTaken() == 0);
    CHECK (! r.hasMissedKey());
    CHECK (r.click (14.0) == Step::none);
    CHECK (missThenClick (r, 20.0) == Step::refreshResponder);
}

VM_TEST ("clicks on buttons, combo boxes, labels and text fields count as control clicks")
{
    juce::ScopedJuceInitialiser_GUI gui;
    juce::Component editor, canvas, toolbar;
    juce::TextButton button;
    juce::Label label;
    juce::TextEditor text;
    juce::ComboBox combo;
    editor.addAndMakeVisible (canvas);
    editor.addAndMakeVisible (toolbar);
    toolbar.addAndMakeVisible (button);
    toolbar.addAndMakeVisible (label);
    toolbar.addAndMakeVisible (combo);
    toolbar.addAndMakeVisible (text);
    CHECK (! nativefocus::isControlClick (&canvas, editor));
    CHECK (! nativefocus::isControlClick (&toolbar, editor));
    CHECK (! nativefocus::isControlClick (&editor, editor));
    CHECK (! nativefocus::isControlClick (nullptr, editor));
    CHECK (nativefocus::isControlClick (&button, editor));
    CHECK (nativefocus::isControlClick (&label, editor));
    CHECK (nativefocus::isControlClick (&combo, editor));
    CHECK (nativefocus::isControlClick (&text, editor));
    if (auto* inner = text.getChildComponent (0)) CHECK (nativefocus::isControlClick (inner, editor)); // its viewport
}

VM_TEST ("FocusRescue does nothing away from macOS")
{
   #if ! JUCE_MAC
    juce::ScopedJuceInitialiser_GUI gui;
    juce::Component editor;
    nativefocus::FocusRescue rescue (editor, "com.apple.logic.pro");
    CHECK (rescue.afterClick (false) == Step::none);
    CHECK (rescue.afterClick (false) == Step::none);
   #endif
}

VM_TEST ("step 3 hands the activation back only while this process is frontmost, waiting (bounded) for a late activation")
{
    // our activation already landed: hand back, at the first check or any later one
    CHECK (handBackDecision (true, false, handBackFirstCheck) == HandBack::handBack);
    CHECK (handBackDecision (true, false, handBackWaitLimit) == HandBack::handBack);
    // the host is still frontmost: our activation may still be in flight; wait, but not past the limit
    int checks = 0;
    double t = handBackFirstCheck;
    while (handBackDecision (false, true, t) == HandBack::wait && checks < 100)
    {
        ++checks;
        t += handBackRecheck;
    }
    CHECK (checks >= 4);                                   // checked several times after the first ...
    CHECK (t <= handBackWaitLimit + 1.0e-9);               // ... the last check no later than the limit
    CHECK (t + handBackRecheck > handBackWaitLimit);       // ... and as late as it allows
    CHECK (handBackDecision (false, true, handBackWaitLimit) == HandBack::done);
    // a late activation that lands within the wait is still handed back
    CHECK (handBackDecision (true, false, handBackFirstCheck + 2 * handBackRecheck) == HandBack::handBack);
    // another application (the user went there) or nothing known: never pull anything to the front
    CHECK (handBackDecision (false, false, handBackFirstCheck) == HandBack::done);
    CHECK (handBackDecision (false, false, handBackWaitLimit) == HandBack::done);
}
