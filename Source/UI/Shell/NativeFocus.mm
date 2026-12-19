// macOS: the first responder of the key window decides where key presses go.
#include "NativeFocus.h"
#import <AppKit/AppKit.h>

namespace vm::ui::nativefocus
{
namespace
{
NSView* viewOf (juce::Component& c)
{
    if (auto* peer = c.getPeer()) return (NSView*) peer->getNativeHandle();
    return nil;
}

juce::String text (NSString* s) { return s != nil ? juce::String::fromUTF8 ([s UTF8String]) : juce::String ("nil"); }
const char* yesNo (bool b) { return b ? "yes" : "no"; }
} // namespace

bool viewReceivesKeys (juce::Component& c)
{
    NSView* view = viewOf (c);
    if (view == nil) return false;
    NSWindow* window = [view window];
    return window != nil && [window isKeyWindow] && [window firstResponder] == view;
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
} // namespace vm::ui::nativefocus
