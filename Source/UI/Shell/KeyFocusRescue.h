// R4-KEYS: when to try to win the host's keyboard focus back, and with which step.
//
// Logic Pro runs Audio Units out of process: the editor's view lives in an AUHostingService process and Logic shows
// it through ViewBridge. Logic hands the keyboard focus to that process only for a plugin view that already existed
// when Logic last became the active application. An editor opened while Logic is in front gets no key at all: every
// key goes to Logic (Delete may delete Logic's region), although inside the service the window is key and the
// editor's view is its first responder. The service cannot see that from its own window state, but it can tell
// that a key went down somewhere (the system's last key-down time) and did not arrive in its own process.
//
// This class is the platform-free decision; NativeFocusMac.mm feeds it times and carries out the steps. A key that
// went elsewhere after a click into the editor, while the editor's window stayed key and nothing was clicked outside
// it, is a missed key. The next click into the editor then takes the next step of a short escalation; once all steps
// are used up, the click after another missed key asks for the hint. Once any key reaches the editor's window, keys
// work for this editor and nothing happens any more. All times are seconds on one clock (macOS: system uptime).
#pragma once

namespace vm::ui
{
class KeyFocusRescue
{
public:
    enum class Step
    {
        none,
        refreshResponder, // 1: make the window key again and give the first responder back and forth
        resignAndMakeKey, // 2: resign the window's key status and make it key again
        activationCycle,  // 3: activate our process, then hand the activation back to the host
        showHint          // every step failed: tell the user how to fix it by hand
    };
    static constexpr int stepCount = 3;

    /** A system key-down this close to one our process got is that key (the two clocks are read separately). */
    static constexpr double sameEventTolerance = 0.15;
    /** A key or click may wait this long in our event queue before our monitor sees it: younger system events are
        judged at the next poll. */
    static constexpr double settleTime = 0.3;
    /** After a step our own window loses and regains key status (asynchronously, for the activation cycle): that
        does not count as the user leaving the editor. */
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

    /** The latest key-down anywhere on the system was at `keyTime` (negative: none known); `now` is when that was
        read. Called by the poll. */
    void systemKeyDown (double keyTime, double now)
    {
        if (now - keyTime >= settleTime) noteSystemKey (keyTime);
    }

    /** The latest mouse-down anywhere on the system was at `t`. One that did not reach our process is a click into
        another window or application: keys after it are not meant for the editor. */
    void systemMouseDown (double t, double now)
    {
        if (t < 0.0 || now - t < settleTime || t <= lastOwnMouse + sameEventTolerance) return;
        focusLeft (t);
    }

    /** The editor's window resigned key status at `t`: keys after it are not meant for the editor. */
    void focusLeft (double t)
    {
        if (t < quietUntil) return;
        if (armedSince >= 0.0 && closedAt < 0.0 && t >= armedSince) closedAt = t;
    }

    /** A click into the editor ended at `t`; `lastSystemKeyDown` is the latest key-down anywhere (negative: none
        known). Returns the step to take now. */
    Step click (double t, double lastSystemKeyDown)
    {
        // events reach our queue in order: a key of ours from before the click has been seen by now
        if (lastSystemKeyDown < t) noteSystemKey (lastSystemKeyDown);
        const bool miss = missedKey && ! keysConfirmed;
        armedSince = t;
        closedAt = -1.0;
        missedKey = false;
        if (! miss) return Step::none;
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
    void noteSystemKey (double keyTime)
    {
        if (keysConfirmed || keyTime < 0.0 || armedSince < 0.0 || keyTime <= armedSince) return;
        if (closedAt >= 0.0 && keyTime >= closedAt) return;            // after the user left the editor
        if (keyTime <= lastOwnKey + sameEventTolerance) return;       // ours (or older than ours)
        missedKey = true;
        missedAt = keyTime;
    }

    double armedSince = -1.0;   // the last click into the editor; negative before the first
    double closedAt = -1.0;     // when the user left the editor after that click; negative while still there
    double lastOwnKey = -1.0e9, lastOwnMouse = -1.0e9;
    double quietUntil = -1.0e9;
    double missedAt = -1.0;
    bool keysConfirmed = false, missedKey = false, hinted = false;
    int steps = 0;
};

inline const char* stepName (KeyFocusRescue::Step s)
{
    switch (s)
    {
        case KeyFocusRescue::Step::none: return "none";
        case KeyFocusRescue::Step::refreshResponder: return "step 1 (make key, first responder round trip)";
        case KeyFocusRescue::Step::resignAndMakeKey: return "step 2 (resign key, make key)";
        case KeyFocusRescue::Step::activationCycle: return "step 3 (activate the service, hand activation back to the host)";
        case KeyFocusRescue::Step::showHint: return "hint (no step left)";
    }
    return "?";
}
} // namespace vm::ui
