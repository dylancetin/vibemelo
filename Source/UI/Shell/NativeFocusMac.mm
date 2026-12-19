// macOS: the first responder of the key window decides where key presses go. Windows and Linux: NativeFocusOther.cpp.
#include "NativeFocus.h"
#import <AppKit/AppKit.h>
#include <Availability.h>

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
} // namespace vm::ui::nativefocus
