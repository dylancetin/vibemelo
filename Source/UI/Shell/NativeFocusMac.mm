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
} // namespace

struct FocusRescue::Impl final : private juce::Timer
{
    explicit Impl (juce::Component& e) : editor (e)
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
        resignObserver = [[NSNotificationCenter defaultCenter] addObserverForName: NSWindowDidResignKeyNotification
                                                                           object: nil
                                                                            queue: nil
                                                                       usingBlock: ^(NSNotification* note)
                                                                       {
                                                                           if ([note object] != nil && [note object] == editorWindow())
                                                                               policy.focusLeft (uptime());
                                                                       }];
        startTimer (250);
    }

    ~Impl() override
    {
        stopTimer();
        if (keyMonitor != nil) [NSEvent removeMonitor: keyMonitor];
        if (mouseMonitor != nil) [NSEvent removeMonitor: mouseMonitor];
        if (resignObserver != nil) [[NSNotificationCenter defaultCenter] removeObserver: resignObserver];
    }

    KeyFocusRescue::Step afterClick()
    {
        if (policy.confirmed()) return KeyFocusRescue::Step::none;
        const double now = uptime();
        const double systemKey = lastSystemEvent (kCGEventKeyDown);
        const auto step = policy.click (now, systemKey);
        if (step != KeyFocusRescue::Step::none) lastStep = step;
        if (keylog::enabled())
        {
            juce::String line ("click; last key anywhere ");
            line << ago (systemKey, now) << ", last key here " << ago (lastOwnKey, now);
            if (step == KeyFocusRescue::Step::none) line << "; no key went elsewhere since the last click, nothing to do";
            else line << "; a key went elsewhere " << ago (policy.missedKeyTime(), now) << " -> " << stepName (step);
            line << "; frontmost " << frontmost();
            rescueLog (line);
        }

        switch (step)
        {
            case KeyFocusRescue::Step::refreshResponder: refreshResponder(); break;
            case KeyFocusRescue::Step::resignAndMakeKey: resignAndMakeKey(); break;
            case KeyFocusRescue::Step::activationCycle: activationCycle(); break;
            case KeyFocusRescue::Step::showHint:
            case KeyFocusRescue::Step::none: break;
        }
        return step;
    }

private:
    juce::Component& editor;
    KeyFocusRescue policy;
    KeyFocusRescue::Step lastStep = KeyFocusRescue::Step::none;
    double lastOwnKey = -1.0;
    bool reportedMiss = false;
    id keyMonitor = nil, mouseMonitor = nil, resignObserver = nil; // held by AppKit until removed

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

    // ---- Timer: a key that went elsewhere, a click outside our process
    void timerCallback() override
    {
        if (policy.confirmed()) return stopTimer();
        const double now = uptime();
        policy.systemMouseDown (lastSystemMouseDown(), now);
        policy.systemKeyDown (lastSystemEvent (kCGEventKeyDown), now);
        const bool missed = policy.hasMissedKey();
        if (missed && ! reportedMiss)
            rescueLog ("a key went to another application " + ago (policy.missedKeyTime(), now) + " (frontmost " + frontmost()
                       + "); the next click into the editor takes the next step");
        reportedMiss = missed;
    }

    // ---- the steps
    void refreshResponder()
    {
        NSView* view = viewOf (editor);
        NSWindow* w = view != nil ? [view window] : nil;
        if (w == nil) return rescueLog ("step 1 skipped: the editor is in no window");
        [w makeFirstResponder: nil];
        if ([w canBecomeKeyWindow]) [w makeKeyWindow];
        [w makeFirstResponder: view];
        rescueLog ("after step 1: " + describe (editor));
    }

    void resignAndMakeKey()
    {
        NSView* view = viewOf (editor);
        NSWindow* w = view != nil ? [view window] : nil;
        if (w == nil) return rescueLog ("step 2 skipped: the editor is in no window");
        // AppKit may skip makeKeyWindow for a window that already thinks it is key; clear that first
        [w resignKeyWindow];
        if ([w canBecomeKeyWindow]) [w makeKeyWindow];
        [w makeFirstResponder: view];
        rescueLog ("after step 2: " + describe (editor));
    }

    // Does what the user does by hand (switch to another application and back): this process becomes the active
    // application, so the host resigns active; shortly after, the host gets the activation back and, with our view
    // existing, can hand the keyboard focus to it. The host must not stay inactive: the hand-back is asked again
    // once if this process is still in front.
    void activationCycle()
    {
        NSRunningApplication* host = [[NSWorkspace sharedWorkspace] frontmostApplication];
        if (host == nil || isOurProcess (host))
            return rescueLog ("step 3 skipped: frontmost is " + appName (host) + ", there is no other application to cycle");

        const bool asked = activateOurProcess();
        rescueLog ("step 3: asked to activate this process (" + juce::String (asked ? "accepted" : "refused") + "), host " + appName (host)
                   + "; frontmost now " + frontmost());

        const juce::Component::SafePointer<juce::Component> safe (&editor);
        dispatch_after (dispatch_time (DISPATCH_TIME_NOW, (int64_t) (0.25 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            if ([host isTerminated]) return;
            const juce::String before = frontmost();
            const bool back = activateApplication (host);
            rescueLog ("step 3: frontmost was " + before + "; handed the activation back to " + appName (host) + " ("
                       + (back ? "accepted" : "refused") + ")");

            dispatch_after (dispatch_time (DISPATCH_TIME_NOW, (int64_t) (0.6 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                if ([host isTerminated]) return;
                NSRunningApplication* front = [[NSWorkspace sharedWorkspace] frontmostApplication];
                if (isOurProcess (front))
                {
                    const bool again = activateApplication (host);
                    rescueLog ("step 3: this process is still frontmost; asked " + appName (host) + " again ("
                               + (again ? "accepted" : "refused") + "), frontmost now " + frontmost());
                }
                auto* e = safe.getComponent();
                rescueLog ("after step 3: frontmost " + frontmost() + "; " + (e != nullptr ? describe (*e) : juce::String ("editor closed")));
            });
        });
    }
};

FocusRescue::FocusRescue (juce::Component& editor) : impl (std::make_unique<Impl> (editor)) {}
FocusRescue::~FocusRescue() = default;
KeyFocusRescue::Step FocusRescue::afterClick() { return impl->afterClick(); }
} // namespace vm::ui::nativefocus
