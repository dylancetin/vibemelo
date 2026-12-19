// macOS: the first responder of the key window decides where key presses go. Windows and Linux: NativeFocusOther.cpp.
#include "NativeFocus.h"
#include "UI/Shell/KeyFocusLog.h"
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <Availability.h>
#include <dispatch/dispatch.h>

namespace vm::ui::nativefocus
{
namespace
{
NSView* viewOf (juce::Component& c)
{
    if (auto* peer = c.getPeer()) return (__bridge NSView*) peer->getNativeHandle();
    return nil;
}

juce::String text (NSString* s) { return s != nil ? juce::String::fromUTF8 ([s UTF8String]) : juce::String ("nil"); }
const char* yesNo (bool b) { return b ? "yes" : "no"; }

/** 150200 -> "15.2", 101500 -> "10.15"; the old four-digit form (1090) as it is. */
juce::String macVersion (long v)
{
    if (v < 100000) return juce::String ((juce::int64) v);
    juce::String s;
    s << (int) (v / 10000) << "." << (int) ((v / 100) % 100);
    if (v % 100 != 0) s << "." << (int) (v % 100);
    return s;
}
} // namespace

bool viewReceivesKeys (juce::Component& c)
{
    NSView* view = viewOf (c);
    if (view == nil) return false;
    NSWindow* window = [view window];
    return window != nil && [window isKeyWindow] && [window firstResponder] == view;
}

bool viewIsFirstResponder (juce::Component& c)
{
    NSView* view = viewOf (c);
    if (view == nil) return false;
    NSWindow* window = [view window];
    if (window == nil) return false;
    NSResponder* responder = [window firstResponder];
    if (responder == view) return true;
    return responder != nil && [responder isKindOfClass: [NSView class]] && [(NSView*) responder isDescendantOf: view];
}

juce::String describe (juce::Component& c)
{
    NSView* view = viewOf (c);
    if (view == nil) return "no native view";
    NSWindow* window = [view window];
    if (window == nil) return "view in no window";

    NSResponder* responder = [window firstResponder];
    juce::String where = "other";
    if (responder == nil) where = "none";
    else if (responder == view) where = "our view";
    else if (responder == window) where = "the window";
    else if ([responder isKindOfClass: [NSView class]])
    {
        NSView* v = (NSView*) responder;
        if ([v isDescendantOf: view]) where = "inside our view";
        else if ([view isDescendantOf: v]) where = "a parent of our view";
    }

    juce::String s;
    s << "window #" << juce::String ((juce::int64) [window windowNumber]) << " " << text (NSStringFromClass ([window class]))
      << ", key " << yesNo ([window isKeyWindow]) << ", main " << yesNo ([window isMainWindow])
      << ", app active " << yesNo ([NSApp isActive]) << ", app key window is ours " << yesNo ([NSApp keyWindow] == window)
      << ", first responder " << where;
    if (responder != nil) s << " (" << text (NSStringFromClass ([responder class])) << ")";
    s << ", view accepts first responder " << yesNo ([view acceptsFirstResponder]);
    return s;
}

juce::String buildInfo()
{
    juce::String s;
    s << "built with macOS SDK " << macVersion ((long) __MAC_OS_X_VERSION_MAX_ALLOWED)
      << " (__MAC_OS_X_VERSION_MAX_ALLOWED " << (juce::int64) __MAC_OS_X_VERSION_MAX_ALLOWED << ")"
      << ", deployment target " << macVersion ((long) __MAC_OS_X_VERSION_MIN_REQUIRED)
      << " (__MAC_OS_X_VERSION_MIN_REQUIRED " << (juce::int64) __MAC_OS_X_VERSION_MIN_REQUIRED << ")";
   #if defined(__clang_version__)
    s << ", clang " __clang_version__;
   #endif
   #if defined(__apple_build_version__)
    s << " (Apple build " << (juce::int64) __apple_build_version__ << ")";
   #endif
    return s;
}

//==============================================================================
// FocusRescue (R4-KEYS, see KeyFocusRescue.h). Logic shows an out-of-process AU's view through ViewBridge and hands
// the keyboard focus to the AUHostingService process only for a view that existed when Logic last became active.
// From inside the service everything looks fine then (window key, our view first responder, app active), so the
// window state cannot tell; the keys themselves can. The system's last key-down time
// (CGEventSourceSecondsSinceLastEventType) is compared with the keys this process receives (a local event monitor:
// it sees every event the process dispatches, whichever view gets it).
namespace
{
double uptime() { return [[NSProcessInfo processInfo] systemUptime]; } // the clock of NSEvent timestamps

/** When the latest event of this type happened anywhere on the system, on the uptime clock; negative if never. */
double lastSystemEvent (CGEventType type)
{
    const double ago = CGEventSourceSecondsSinceLastEventType (kCGEventSourceStateHIDSystemState, type);
    const double now = uptime();
    if (! (ago >= 0.0) || ago > now) return -1.0; // NaN, or nothing since startup
    return now - ago;
}

double lastSystemMouseDown()
{
    return juce::jmax (lastSystemEvent (kCGEventLeftMouseDown), lastSystemEvent (kCGEventRightMouseDown), lastSystemEvent (kCGEventOtherMouseDown));
}

juce::String ago (double t, double now)
{
    if (t < 0.0) return "never";
    return juce::String (now - t, 2) + " s ago";
}

bool isOurProcess (NSRunningApplication* app)
{
    return app != nil && [app processIdentifier] == [[NSProcessInfo processInfo] processIdentifier];
}

juce::String appName (NSRunningApplication* app)
{
    if (app == nil) return "none";
    juce::String s = text ([app localizedName]);
    s << " (pid " << (int) [app processIdentifier] << (isOurProcess (app) ? ", this process" : "") << ")";
    return s;
}

juce::String frontmost() { return appName ([[NSWorkspace sharedWorkspace] frontmostApplication]); }

void rescueLog (const juce::String& line)
{
    if (keylog::enabled()) keylog::write ("focus rescue: " + line);
}

/** Makes this process the active application. In the service [NSApp isActive] already says yes, so the
    NSApplication calls may do nothing; the NSRunningApplication call goes through the window server. Returns what
    that call returned. */
bool activateOurProcess()
{
    if (@available (macOS 14.0, *)) [NSApp activate];
   #pragma clang diagnostic push
   #pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [NSApp activateIgnoringOtherApps: YES];
    return [[NSRunningApplication currentApplication] activateWithOptions: NSApplicationActivateIgnoringOtherApps];
   #pragma clang diagnostic pop
}

/** Makes `app` the active application again. macOS 14 activates cooperatively: the active application (us, after
    activateOurProcess) yields to it first. */
bool activateApplication (NSRunningApplication* app)
{
    if (@available (macOS 14.0, *))
    {
        [NSApp yieldActivationToApplication: app];
        if ([app activateFromApplication: [NSRunningApplication currentApplication] options: 0]) return true;
    }
   #pragma clang diagnostic push
   #pragma clang diagnostic ignored "-Wdeprecated-declarations"
    return [app activateWithOptions: NSApplicationActivateIgnoringOtherApps];
   #pragma clang diagnostic pop
}

bool isRescueHostApp (NSRunningApplication* app, const juce::String& hostId)
{
    if (app == nil || isOurProcess (app)) return false;
    NSString* bundleId = [app bundleIdentifier];
    if (bundleId == nil) return false;
    return isRescueHost (text (bundleId).toStdString(), hostId.toStdString());
}

/** True if a window of ours that must keep the focus is open: a modal window or sheet, or a JUCE modal component
    (file chooser, popup menu, call-out, alert). */
bool dialogOpen()
{
    if ([NSApp modalWindow] != nil) return true;
    auto* modal = juce::ModalComponentManager::getInstanceWithoutCreating();
    return modal != nullptr && modal->getNumModalComponents() > 0;
}
} // namespace

struct FocusRescue::Impl final : private juce::Timer
{
    Impl (juce::Component& e, const juce::String& id) : editor (e), hostId (id)
    {
        keyMonitor = [NSEvent addLocalMonitorForEventsMatchingMask: NSEventMaskKeyDown
                                                           handler: ^NSEvent* (NSEvent* event)
                                                           {
                                                               keyEvent (event);
                                                               return event;
                                                           }];
        mouseMonitor = [NSEvent addLocalMonitorForEventsMatchingMask: NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown | NSEventMaskOtherMouseDown
                                                             handler: ^NSEvent* (NSEvent* event)
                                                             {
                                                                 policy.mouseReceived ([event timestamp]);
                                                                 return event;
                                                             }];
        // queue nil: the blocks run synchronously when the notification is posted, so none can run after ~Impl
        resignObserver = [[NSNotificationCenter defaultCenter] addObserverForName: NSWindowDidResignKeyNotification
                                                                           object: nil
                                                                            queue: nil
                                                                       usingBlock: ^(NSNotification* note)
                                                                       {
                                                                           if ([NSThread isMainThread] && [note object] != nil && [note object] == editorWindow())
                                                                               policy.windowResigned (uptime());
                                                                       }];
        // application switches are posted to the workspace's own notification centre, not the default one; should one
        // come on another thread, it is handed to the main thread, and dropped if this object is gone by then
        const std::shared_ptr<bool> token = alive;
        activateObserver = [[[NSWorkspace sharedWorkspace] notificationCenter] addObserverForName: NSWorkspaceDidActivateApplicationNotification
                                                                                           object: nil
                                                                                            queue: nil
                                                                                       usingBlock: ^(NSNotification* note)
                                                                                       {
                                                                                           NSRunningApplication* app = [[note userInfo] objectForKey: NSWorkspaceApplicationKey];
                                                                                           const double t = uptime();
                                                                                           if ([NSThread isMainThread])
                                                                                           {
                                                                                               appActivated (app, t);
                                                                                               return;
                                                                                           }
                                                                                           dispatch_async (dispatch_get_main_queue(), ^{
                                                                                               if (*token) appActivated (app, t);
                                                                                           });
                                                                                       }];
        startTimer ((int) (KeyFocusRescue::pollInterval * 1000.0));
    }

    ~Impl() override
    {
        *alive = false;
        stopTimer();
        if (keyMonitor != nil) [NSEvent removeMonitor: keyMonitor];
        if (mouseMonitor != nil) [NSEvent removeMonitor: mouseMonitor];
        if (resignObserver != nil) [[NSNotificationCenter defaultCenter] removeObserver: resignObserver];
        if (activateObserver != nil) [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver: activateObserver];
    }

    KeyFocusRescue::Step afterClick (bool onControl)
    {
        if (policy.confirmed()) return KeyFocusRescue::Step::none;
        const double now = uptime();
        NSWindow* window = editorWindow();
        NSRunningApplication* front = [[NSWorkspace sharedWorkspace] frontmostApplication];
        KeyFocusRescue::Click c;
        c.editorWindowIsKey = window != nil && [NSApp keyWindow] == window;
        c.dialogOpen = dialogOpen() || (window != nil && [window attachedSheet] != nil);
        c.onControl = onControl;
        c.hostFrontmost = isRescueHostApp (front, hostId);
        const bool hadMiss = policy.hasMissedKey();
        const auto step = policy.click (now, c);
        if (step != KeyFocusRescue::Step::none) lastStep = step;
        if (keylog::enabled())
        {
            juce::String line ("click; last key anywhere ");
            line << ago (lastSystemEvent (kCGEventKeyDown), now) << ", last key here " << ago (lastOwnKey, now);
            if (step != KeyFocusRescue::Step::none) line << "; a key went to the host " << ago (policy.missedKeyTime(), now) << " -> " << stepName (step);
            else if (! hadMiss) line << "; no key went to the host since the last click, nothing to do";
            else if (! c.editorWindowIsKey || c.dialogOpen)
                line << "; a key went to the host, but the editor's window is not key (" << yesNo (c.editorWindowIsKey) << ") or a dialog is open ("
                     << yesNo (c.dialogOpen) << "): waiting for a later click";
            else if (c.onControl) line << "; a key went to the host, but this click was on a control: waiting for a click elsewhere";
            else if (! c.hostFrontmost) line << "; a key went to the host, but the host is not frontmost: nothing to do";
            else line << "; a key went to the host, every step is used up";
            line << "; frontmost " << appName (front);
            rescueLog (line);
        }

        switch (step)
        {
            case KeyFocusRescue::Step::refreshResponder: refreshResponder(); break;
            case KeyFocusRescue::Step::orderFrontAndMakeKey: orderFrontAndMakeKey(); break;
            case KeyFocusRescue::Step::activationCycle: activationCycle (front); break;
            case KeyFocusRescue::Step::showHint:
            case KeyFocusRescue::Step::none: break;
        }
        return step;
    }

private:
    juce::Component& editor;
    const juce::String hostId;
    KeyFocusRescue policy;
    KeyFocusRescue::Step lastStep = KeyFocusRescue::Step::none;
    double lastOwnKey = -1.0;
    bool reportedMiss = false;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true); // main thread only
    id keyMonitor = nil, mouseMonitor = nil, resignObserver = nil, activateObserver = nil; // held by AppKit until removed

    NSWindow* editorWindow()
    {
        NSView* view = viewOf (editor);
        return view != nil ? [view window] : nil;
    }

    void keyEvent (NSEvent* event)
    {
        NSWindow* window = editorWindow();
        const bool inEditor = window != nil && [event window] == window;
        const bool wasConfirmed = policy.confirmed();
        lastOwnKey = juce::jmax (lastOwnKey, (double) [event timestamp]);
        policy.keyReceived ([event timestamp], inEditor);
        if (! wasConfirmed && policy.confirmed())
        {
            stopTimer();
            rescueLog ("keys reach the editor (" + juce::String (policy.stepsTaken() == 0 ? "no step was needed" : juce::String ("after ") + stepName (lastStep))
                       + "); watching stops for this editor");
        }
    }

    void appActivated (NSRunningApplication* app, double t)
    {
        if (app == nil || isOurProcess (app) || policy.confirmed()) return;
        const bool hadMiss = policy.hasMissedKey();
        policy.otherAppActivated (t);
        if (hadMiss) rescueLog (appName (app) + " became active: the key that went elsewhere no longer counts");
    }

    // ---- Timer: a key that went to the host, a click outside our process
    void timerCallback() override
    {
        if (policy.confirmed()) return stopTimer();
        const double now = uptime();
        NSRunningApplication* front = [[NSWorkspace sharedWorkspace] frontmostApplication];
        policy.systemMouseDown (lastSystemMouseDown(), now);
        policy.systemKeyDown (lastSystemEvent (kCGEventKeyDown), now, isRescueHostApp (front, hostId));
        const bool missed = policy.hasMissedKey();
        if (missed && ! reportedMiss)
            rescueLog ("a key went to the host " + ago (policy.missedKeyTime(), now) + " (frontmost " + appName (front)
                       + "); the next click into the editor takes the next step");
        reportedMiss = missed;
    }

    // ---- the steps (only while the editor's window is key and no dialog of ours is open, see afterClick)
    void refreshResponder()
    {
        NSView* view = viewOf (editor);
        NSWindow* w = view != nil ? [view window] : nil;
        if (w == nil) return rescueLog ("step 1 skipped: the editor is in no window");
        // the nil round trip makes JUCE's focused component lose and regain focus: not while text is being edited
        if (dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) == nullptr)
            [w makeFirstResponder: nil];
        if ([w canBecomeKeyWindow]) [w makeKeyWindow];
        [w makeFirstResponder: view];
        rescueLog ("after step 1: " + describe (editor));
    }

    void orderFrontAndMakeKey()
    {
        NSView* view = viewOf (editor);
        NSWindow* w = view != nil ? [view window] : nil;
        if (w == nil) return rescueLog ("step 2 skipped: the editor is in no window");
        if ([w canBecomeKeyWindow]) [w makeKeyAndOrderFront: nil];
        [w makeFirstResponder: view];
        rescueLog ("after step 2: " + describe (editor));
    }

    // Does what the user does by hand (switch to another application and back): this process becomes the active
    // application, so the host resigns active; shortly after, the host gets the activation back and, with our view
    // existing, can hand the keyboard focus to it. Only while the host is frontmost (afterClick checked that), and the
    // activation is handed back only while this process is still frontmost: if the user went to another application
    // in between, or our activation was refused, nothing is pulled to the front. Our activation may land late: the
    // hand-back is checked for up to handBackWaitLimit while the host is still frontmost, and asked once more if this
    // process is still frontmost after it.
    void activationCycle (NSRunningApplication* host)
    {
        if (! isRescueHostApp (host, hostId))
            return rescueLog ("step 3 skipped: frontmost is " + appName (host) + ", not the host");

        const bool asked = activateOurProcess();
        rescueLog ("step 3: asked to activate this process (" + juce::String (asked ? "accepted" : "refused") + "), host " + appName (host)
                   + "; frontmost now " + frontmost());

        handBackLater (host, hostId, juce::Component::SafePointer<juce::Component> (&editor), handBackFirstCheck, handBackFirstCheck);
    }

    // Step 3's hand-back, checked (bounded, see handBackDecision) until our activation has landed. Static: the
    // blocks never touch the Impl (the editor may be closed by then); they keep the host (retained by the block
    // copy), a copy of hostId and a SafePointer to the editor.
    static void handBackLater (NSRunningApplication* host, const juce::String& hostIdCopy,
                               const juce::Component::SafePointer<juce::Component>& safe, double delay, double sinceAsked)
    {
        const juce::String id (hostIdCopy);
        const juce::Component::SafePointer<juce::Component> editorRef (safe);
        dispatch_after (dispatch_time (DISPATCH_TIME_NOW, (int64_t) (delay * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            if ([host isTerminated]) return;
            NSRunningApplication* front = [[NSWorkspace sharedWorkspace] frontmostApplication];
            switch (handBackDecision (isOurProcess (front), isRescueHostApp (front, id), sinceAsked))
            {
                case HandBack::wait:
                    handBackLater (host, id, editorRef, handBackRecheck, sinceAsked + handBackRecheck);
                    return;

                case HandBack::done:
                    rescueLog ("step 3: frontmost is " + appName (front) + " after " + juce::String (sinceAsked, 2)
                               + " s, not this process; no hand-back needed");
                    return;

                case HandBack::handBack:
                    break;
            }
            const bool back = activateApplication (host);
            rescueLog ("step 3: handed the activation back to " + appName (host) + " after " + juce::String (sinceAsked, 2)
                       + " s (" + (back ? "accepted" : "refused") + ")");

            dispatch_after (dispatch_time (DISPATCH_TIME_NOW, (int64_t) (0.6 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                if ([host isTerminated]) return;
                if (isOurProcess ([[NSWorkspace sharedWorkspace] frontmostApplication]))
                {
                    const bool again = activateApplication (host);
                    rescueLog ("step 3: this process is still frontmost; asked " + appName (host) + " again ("
                               + (again ? "accepted" : "refused") + "), frontmost now " + frontmost());
                }
                auto* e = editorRef.getComponent();
                rescueLog ("after step 3: frontmost " + frontmost() + "; " + (e != nullptr ? describe (*e) : juce::String ("editor closed")));
            });
        });
    }
};

FocusRescue::FocusRescue (juce::Component& editor, const juce::String& hostId) : impl (std::make_unique<Impl> (editor, hostId)) {}
FocusRescue::~FocusRescue() = default;
KeyFocusRescue::Step FocusRescue::afterClick (bool onControl) { return impl->afterClick (onControl); }
} // namespace vm::ui::nativefocus
