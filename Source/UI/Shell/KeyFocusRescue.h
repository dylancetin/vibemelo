// R4-KEYS: when to try to win the host's keyboard focus back, and with which step.
//
// Logic Pro runs Audio Units out of process: the editor's view lives in an AUHostingService process and Logic shows
// it through ViewBridge. Logic hands the keyboard focus to that process only for a plugin view that already existed
// when Logic last became the active application. An editor opened while Logic is in front gets no key at all: every
// key goes to Logic (Delete may delete Logic's region), although inside the service the window is key and the
// editor's view is its first responder. The service cannot see that from its own window state, but it can tell
// that a key went down somewhere (the system's last key-down time) and did not arrive in its own process.
//
// This class is the platform-free decision; NativeFocusMac.mm feeds it times and carries out the steps, and only
// for an AU editor in Logic's out-of-process service (rescueApplies). A click into the editor opens a watch; it
// closes when the user clicks outside our process or the editor's window resigns key, and any application switch
// drops everything seen so far (an activation cycle of Logic is the cure, and Cmd-Tab's own Tab is no miss). A key
// inside an open watch that went elsewhere, judged by the poll once our own event would have arrived, is a missed
// key. The next click into the editor then takes the next step of a short escalation, if the editor's window is key,
// none of our dialogs or menus is open, the click was not on a control, and Logic is the frontmost application. Once
// all steps are used up, the click after another missed key asks for the hint. Once any key reaches the editor's
// window, keys work for this editor and nothing happens any more. All times are seconds on one clock (macOS: system
// uptime).
#pragma once

#include <cctype>
#include <cstddef>
#include <string_view>

namespace vm::ui
{
namespace keyfocusdetail
{
inline bool containsIgnoreCase (std::string_view text, std::string_view part)
{
    if (part.empty()) return true;
    for (std::size_t i = 0; i + part.size() <= text.size(); ++i)
    {
        std::size_t j = 0;
        while (j < part.size()
               && std::tolower (static_cast<unsigned char> (text[i + j])) == std::tolower (static_cast<unsigned char> (part[j])))
            ++j;
        if (j == part.size()) return true;
    }
    return false;
}

inline bool startsWithIgnoreCase (std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && containsIgnoreCase (text.substr (0, prefix.size()), prefix);
}
} // namespace keyfocusdetail

/** Whether an editor needs the rescue at all: an Audio Unit editor for Logic (`hostIsLogic`), in another process
    than Logic itself (`processName`, the file name of the running executable: Logic's AUHostingService). In Logic's
    own process, in other hosts and in other plugin formats the keys reach the editor the normal way. */
inline bool rescueApplies (bool audioUnit, bool hostIsLogic, std::string_view processName)
{
    if (! audioUnit || ! hostIsLogic || processName.empty()) return false;
    if (keyfocusdetail::containsIgnoreCase (processName, "AUHostingService")) return true;
    return ! keyfocusdetail::containsIgnoreCase (processName, "logic");
}

/** Whether the application with this bundle identifier is the host the rescue works for: Logic ("com.apple.logic10",
    "com.apple.logic.pro", ...) or whatever the AU wrapper reported as the host. */
inline bool isRescueHost (std::string_view bundleId, std::string_view hostIdReportedByWrapper)
{
    if (bundleId.empty()) return false;
    if (keyfocusdetail::startsWithIgnoreCase (bundleId, "com.apple.logic")) return true;
    return bundleId.size() == hostIdReportedByWrapper.size() && keyfocusdetail::startsWithIgnoreCase (bundleId, hostIdReportedByWrapper);
}

/** What was true when a click into the editor ended (KeyFocusRescue::click). */
struct FocusClick
{
    bool editorWindowIsKey = true; // the application's key window is the editor's window
    bool dialogOpen = false;       // a modal window, sheet, file chooser, popup menu, call-out or alert of ours is open
    bool onControl = false;        // on a button, menu box, label or text field (it may have opened a window)
    bool hostFrontmost = true;     // the host is the frontmost application
};

class KeyFocusRescue
{
public:
    enum class Step
    {
        none,
        refreshResponder,     // 1: make the window key again and give the first responder back and forth
        orderFrontAndMakeKey, // 2: order the window front as the key window, our view its first responder
        activationCycle,      // 3: activate our process, then hand the activation back to the host
        showHint              // every step failed: tell the user how to fix it by hand
    };
    static constexpr int stepCount = 3;

    /** What was true when a click into the editor ended (see FocusClick). */
    using Click = FocusClick;

    /** A system key-down this close to one our process got is that key (the two clocks are read separately). */
    static constexpr double sameEventTolerance = 0.15;
    /** A key may wait this long in our event queue before our monitor sees it: younger system keys are judged at a
        later poll. */
    static constexpr double keySettleTime = 0.3;
    /** The same for a mouse-down; shorter, so that a click outside closes the watch before a quick click back. */
    static constexpr double mouseSettleTime = 0.1;
    /** How often the platform side should poll (seconds). */
    static constexpr double pollInterval = 0.1;
    /** After a step our own window loses and regains key status (asynchronously, for the activation cycle): that
        does not count as the user leaving the editor. Only for windowResigned: real clicks and application switches
        always count. */
    static constexpr double quietAfterStep = 1.5;

    /** A key reached our process at `t`; `inEditorWindow`: in the editor's own window (not e.g. a popup menu), which
        proves that keys work for this editor. */
    void keyReceived (double t, bool inEditorWindow)
    {
        if (t > lastOwnKey) lastOwnKey = t;
        if (inEditorWindow) keysConfirmed = true;
        if (missedKey && t + sameEventTolerance >= missedAt) missedKey = false; // it arrived after all
    }

    /** A mouse button went down in our process at `t` (in the editor or one of our popups). */
    void mouseReceived (double t)
    {
        if (t > lastOwnMouse) lastOwnMouse = t;
    }

    /** Poll, after systemMouseDown: the latest key-down anywhere on the system was at `keyTime` (negative: none
        known); `now` is when that was read. `hostFrontmost`: the host is the frontmost application, so that a key
        that did not reach us went to the host (else it was typed into another application). */
    void systemKeyDown (double keyTime, double now, bool hostFrontmost = true)
    {
        if (hostFrontmost && now - keyTime >= keySettleTime) noteSystemKey (keyTime);
    }

    /** Poll: the latest mouse-down anywhere on the system was at `t`. One that did not reach our process is a click
        into another window or application: keys after it are not meant for the editor. */
    void systemMouseDown (double t, double now)
    {
        if (t < 0.0 || now - t < mouseSettleTime || t <= lastOwnMouse + sameEventTolerance) return;
        close (t);
    }

    /** The editor's window resigned key status at `t`: keys after it are not meant for the editor. Ignored right
        after a step, which moves the key status itself. */
    void windowResigned (double t)
    {
        if (t < quietUntil) return;
        close (t);
    }

    /** Another application than ours became the active one at `t` (Cmd-Tab, a click into another application, our
        own activation cycle handing back to the host). Keys up to now no longer count: the Tab of Cmd-Tab went down
        before the switch, keys after it went to that application, and an activation cycle of the host while the
        editor exists is what makes the keys work. */
    void otherAppActivated (double t)
    {
        missedKey = false;
        if (t > ignoreKeysUntil) ignoreKeysUntil = t;
        close (t);
    }

    /** A click into the editor ended at `t`. Returns the step to take now. */
    Step click (double t, const Click& c = {})
    {
        // a window the click may just have opened (or that was open) keeps the focus; nothing is used up
        if (! c.editorWindowIsKey || c.dialogOpen) return Step::none;
        open (t);
        if (c.onControl) return Step::none; // the miss stays for the next click on the canvas or the background

        const bool miss = missedKey && ! keysConfirmed;
        if (missedKey && t > ignoreKeysUntil) ignoreKeysUntil = t; // a judged miss is used up by this click
        missedKey = false;
        if (! miss || ! c.hostFrontmost) return Step::none; // a click from another application: that was the cycle
        if (steps < stepCount)
        {
            ++steps;
            quietUntil = t + quietAfterStep;
            return static_cast<Step> (steps);
        }
        if (! hinted)
        {
            hinted = true;
            return Step::showHint;
        }
        return Step::none;
    }

    bool confirmed() const { return keysConfirmed; }
    int stepsTaken() const { return steps; }
    bool hintShown() const { return hinted; }
    /** A key went elsewhere since the last click (judged so far). */
    bool hasMissedKey() const { return missedKey && ! keysConfirmed; }
    double missedKeyTime() const { return missedAt; }

private:
    struct Watch
    {
        double from = -1.0, until = -1.0; // a click into the editor; when the user left (negative: still open)
        bool contains (double t) const { return from >= 0.0 && t > from && (until < 0.0 || t < until); }
        bool isOpen() const { return from >= 0.0 && until < 0.0; }
    };

    void open (double t)
    {
        if (watch.isOpen()) return;
        previous = watch; // keys in it may not be judged yet
        watch = { t, -1.0 };
    }

    void close (double t)
    {
        if (watch.isOpen() && t >= watch.from) watch.until = t;
    }

    void noteSystemKey (double keyTime)
    {
        if (keysConfirmed || keyTime < 0.0 || keyTime <= ignoreKeysUntil) return;
        if (! watch.contains (keyTime) && ! previous.contains (keyTime)) return; // no click before it, or left since
        if (keyTime <= lastOwnKey + sameEventTolerance) return;                  // ours (or older than ours)
        missedKey = true;
        missedAt = keyTime;
    }

    Watch watch, previous;
    double lastOwnKey = -1.0e9, lastOwnMouse = -1.0e9;
    double quietUntil = -1.0e9;
    double ignoreKeysUntil = -1.0e9; // keys up to here are judged already, or from before an application switch
    double missedAt = -1.0;
    bool keysConfirmed = false, missedKey = false, hinted = false;
    int steps = 0;
};

/** Step 3, after our process asked to be activated: whether to hand the activation back to the host now. The
    activation may land late, so this is asked at handBackFirstCheck and then every handBackRecheck seconds until
    handBackWaitLimit (`sinceAsked`: seconds since the activation was asked for). Only while this process is
    frontmost is the host activated again; while the host is still frontmost, the wait goes on (bounded); any other
    frontmost application (the user went there, or nothing is known) ends it without touching anything. */
enum class HandBack
{
    handBack, // this process is frontmost: activate the host again
    wait,     // the host is still frontmost: our activation may still land; ask again later
    done      // nothing to do (any more)
};

constexpr double handBackFirstCheck = 0.25;
constexpr double handBackRecheck = 0.15;
constexpr double handBackWaitLimit = 1.0;

inline HandBack handBackDecision (bool ourProcessFrontmost, bool hostFrontmost, double sinceAsked)
{
    if (ourProcessFrontmost) return HandBack::handBack;
    if (hostFrontmost && sinceAsked + handBackRecheck <= handBackWaitLimit + 1.0e-9) return HandBack::wait;
    return HandBack::done;
}

inline const char* stepName (KeyFocusRescue::Step s)
{
    switch (s)
    {
        case KeyFocusRescue::Step::none: return "none";
        case KeyFocusRescue::Step::refreshResponder: return "step 1 (make key, first responder round trip)";
        case KeyFocusRescue::Step::orderFrontAndMakeKey: return "step 2 (order front as key window, first responder)";
        case KeyFocusRescue::Step::activationCycle: return "step 3 (activate the service, hand activation back to the host)";
        case KeyFocusRescue::Step::showHint: return "hint (no step left)";
    }
    return "?";
}
} // namespace vm::ui
