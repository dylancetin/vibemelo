#include "KeyFocusLog.h"
#include <memory>
#include <typeinfo>
#if defined(__GNUG__)
 #include <cxxabi.h>
 #include <cstdlib>
#endif

namespace vm::ui::keylog
{
namespace
{
struct State
{
    juce::File folderOverride;
    bool on = false;
    std::unique_ptr<juce::FileOutputStream> out;
};

State& state()
{
    static State s;
    return s;
}

constexpr juce::int64 maxLogBytes = 4 * 1024 * 1024; // then keys.log becomes keys.1.log and a new one starts

juce::String className (const juce::Component& c)
{
    const char* raw = typeid (c).name();
    juce::String name (raw);
   #if defined(__GNUG__)
    int status = 0;
    if (char* demangled = abi::__cxa_demangle (raw, nullptr, nullptr, &status))
    {
        if (status == 0) name = juce::String (demangled);
        std::free (demangled);
    }
   #endif
    name = name.fromLastOccurrenceOf ("::", false, false).fromLastOccurrenceOf (" ", false, false); // "class X" on MSVC
    return name;
}
} // namespace

juce::File folder()
{
    if (state().folderOverride != juce::File()) return state().folderOverride;
   #if JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Logs/VibeMelo");
   #else
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("VibeMelo/Logs");
   #endif
}

void setFolderForTesting (const juce::File& f)
{
    state().folderOverride = f;
    state().out.reset();
}

bool refresh()
{
    auto& s = state();
    s.on = folder().getChildFile ("keys.enable").existsAsFile();
    if (! s.on) s.out.reset();
    return s.on;
}

bool enabled() { return state().on; }

void write (const juce::String& line)
{
    auto& s = state();
    if (! s.on) return;
    if (s.out == nullptr)
    {
        const auto file = folder().getChildFile ("keys.log");
        if (file.getSize() > maxLogBytes) file.moveFileTo (folder().getChildFile ("keys.1.log"));
        s.out = std::make_unique<juce::FileOutputStream> (file); // appends
        if (s.out->failedToOpen())
        {
            s.out.reset();
            s.on = false; // nowhere to write: stay quiet
            return;
        }
    }
    s.out->writeText (juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H:%M:%S.")
                          + juce::String (juce::Time::getCurrentTime().getMilliseconds()).paddedLeft ('0', 3) + "  " + line + "\n",
                      false, false, nullptr);
    s.out->flush();
}

juce::String describe (const juce::Component* c, int depth)
{
    if (c == nullptr) return "none";
    juce::String text;
    for (int i = 0; c != nullptr && i < depth; ++i, c = c->getParentComponent())
        text << (i == 0 ? "" : " < ") << className (*c);
    if (c != nullptr) text << " < ...";
    return text;
}

juce::String describe (const juce::KeyPress& k)
{
    return k.getTextDescription() + " (code " + juce::String (k.getKeyCode()) + ", mods " + juce::String (k.getModifiers().getRawFlags()) + ")";
}
} // namespace vm::ui::keylog
