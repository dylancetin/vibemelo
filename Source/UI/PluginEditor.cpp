#include "PluginEditor.h"
#include "UI/NoteEditor/NoteEditorPanel.h"
#include "UI/Panels/Dialogs.h"
#include "UI/Panels/InspectorPanel.h"
#include "UI/Shell/CommandInfo.h"
#include "UI/Shell/EditorSize.h"
#include "UI/Shell/KeyFocusLog.h"
#include "UI/Shell/KeyRouting.h"
#include "UI/Shell/MenuModel.h"
#include "UI/Shell/NativeFocus.h"
#include "UI/Shell/ShellActions.h"
#include "UI/Shell/ShellLayout.h"
#include "UI/Shell/StatusBar.h"
#include "UI/Shell/ToolBar.h"
#include "UI/Shell/TopBar.h"
#include "UI/Shell/TrackList.h"
#include "UI/Shell/VmLookAndFeel.h"

using namespace vm::ui;

namespace
{
constexpr int menuBarHeight = 26;
constexpr int splitterWidth = 5;
constexpr int minCentreWidth = 360;

/**
    The editor's resize corner in a host. JUCE's own corner only takes clicks in its bottom-right triangle, the part
    that the rounded corner of a macOS window clips off, so in Logic the grip was half hidden and could not be
    grabbed. This one takes the mouse in its whole square and draws its lines clear of the corner.
*/
class ResizeGrip final : public juce::ResizableCornerComponent
{
public:
    static constexpr int size = 22, inset = 6;
    using juce::ResizableCornerComponent::ResizableCornerComponent;
    std::function<void()> onDragStart; // before the drag takes the editor's bounds and limits

    bool hitTest (int, int) override { return true; }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (onDragStart) onDragStart();
        juce::ResizableCornerComponent::mouseDown (e);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (isMouseOverOrDragging() ? theme::accent : theme::textDim.withMultipliedAlpha (0.8f));
        const auto right = float (getWidth() - inset), bottom = float (getHeight() - inset);
        for (const float d : { 4.0f, 8.0f, 12.0f })
            g.drawLine (right - d, bottom, right, bottom - d, 1.25f);
    }
};

/** Which host's key commands come before ours (see hostTakesKey). */
HostKeys detectHostKeys()
{
    if (standaloneBridge().previewHostUi) // screenshot aid: standalone option --host-ui=logic
        return standaloneBridge().previewLogicKeys ? HostKeys::Logic : HostKeys::None;
    const juce::PluginHostType host;
    if (host.isLogic() || host.isGarageBand() || host.isMainStage()
        || juce::PluginHostType::hostIdReportedByWrapper.containsIgnoreCase ("logic")
        || juce::PluginHostType::getHostPath().containsIgnoreCase ("Logic"))
        return HostKeys::Logic;
    return HostKeys::None;
}

/** The user area of the display the editor is about to open on: the one under the mouse (the user just clicked
    in the host to open it), else the main display; empty if there is no display. */
juce::Rectangle<int> openingDisplayArea()
{
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    if (const auto* d = displays.getDisplayForPoint (juce::Desktop::getMousePosition())) return d->userArea;
    if (const auto* d = displays.getPrimaryDisplay()) return d->userArea;
    return {};
}

bool usesNativeMenuBar (bool standalone)
{
   #if JUCE_MAC
    return standalone;
   #else
    juce::ignoreUnused (standalone);
    return false;
   #endif
}
} // namespace

struct VibeMeloEditor::Shell : private vm::SessionListener, private juce::ChangeListener
{
    Shell (VibeMeloEditor& e, VibeMeloProcessor& p)
        : editor (e), ctx (p.engine(), p.isStandalone() && ! standaloneBridge().previewHostUi), layout (restoreState (ctx)), actions (ctx, e), menuModel (ctx, actions), topBar (ctx, actions, layout),
          toolBar (ctx, actions, layout), trackList (ctx, actions), noteEditor (ctx), inspector (ctx), statusBar (ctx), mismatchNotice (ctx), emptyState (ctx),
          tooltips (&e, 650)
    {
        actions.registerCommands();
        actions.onStatus = [this] (const juce::String& text) { statusBar.showMessage (text); };
        ctx.commands.set (Command::ToggleTrackList, [this] { setPanelVisible (layout.trackListVisible, ! layout.trackListVisible); }, {},
                          [this] { return layout.trackListVisible; });
        ctx.commands.set (Command::ToggleInspector, [this] { setPanelVisible (layout.inspectorVisible, ! layout.inspectorVisible); }, {},
                          [this] { return layout.inspectorVisible; });

        if (usesNativeMenuBar (ctx.standalone))
        {
           #if JUCE_MAC
            juce::MenuBarModel::setMacMainMenu (&menuModel);
           #endif
        }
        else
        {
            menuBar = std::make_unique<juce::MenuBarComponent> (&menuModel);
            menuBar->setWantsKeyboardFocus (false);
            editor.addAndMakeVisible (*menuBar);
        }

        for (auto* c : std::initializer_list<juce::Component*> { &topBar, &toolBar, &noteEditor, &trackList, &inspector, &statusBar, &trackListSplitter,
                                                                  &inspectorSplitter })
            editor.addAndMakeVisible (*c);
        editor.addChildComponent (emptyState);
        emptyState.isMonoInstance = [&p]
        {
            if (standaloneBridge().previewHostUi) return standaloneBridge().previewMonoInstance;
            return ! p.isStandalone() && p.hasMonoOutput();
        };
        emptyState.onVisibilityMayHaveChanged = [this] { updateEmptyState(); };
        editor.addChildComponent (mismatchNotice);
        mismatchNotice.onVisibilityChanged = [this] { layoutMismatchNotice(); };

        trackListSplitter.onDragStart = [this] { dragStartWidth = layout.trackListWidth; };
        trackListSplitter.onDrag = [this] (int delta) { setPanelWidth (layout.trackListWidth, dragStartWidth + delta, true); };
        trackListSplitter.onDoubleClick = [this] { setPanelWidth (layout.trackListWidth, ShellLayout().trackListWidth, true); };
        inspectorSplitter.onDragStart = [this] { dragStartWidth = layout.inspectorWidth; };
        inspectorSplitter.onDrag = [this] (int delta) { setPanelWidth (layout.inspectorWidth, dragStartWidth - delta, false); };
        inspectorSplitter.onDoubleClick = [this] { setPanelWidth (layout.inspectorWidth, ShellLayout().inspectorWidth, false); };

        topBar.onLayoutChanged = [this]
        {
            saveLayout();
            toolBar.refresh();
        };

        ctx.session.addListener (this);
        ctx.view.addChangeListener (this);
        topBar.refresh();
        toolBar.refresh();
    }

    ~Shell() override
    {
        ctx.view.removeChangeListener (this);
        ctx.session.removeListener (this);
        closeAllDialogs();
       #if JUCE_MAC
        if (usesNativeMenuBar (ctx.standalone)) juce::MenuBarModel::setMacMainMenu (nullptr);
       #endif
    }

    /** Layout and view options as the session remembers them; runs before the bars and panels are created. */
    static ShellLayout restoreState (AppContext& context)
    {
        ShellLayout l;
        l.load (context.session.uiState());
        loadViewOptions (context.view, context.session.uiState());
        return l;
    }

    void saveLayout() { layout.save (ctx.session.uiState()); }

    void setPanelVisible (bool& flag, bool visible)
    {
        flag = visible;
        saveLayout();
        editor.resized();
        topBar.refresh();
        menusChanged();
    }

    void setPanelWidth (int& width, int wanted, bool isTrackList)
    {
        const int other = isTrackList ? (layout.inspectorVisible ? layout.inspectorWidth : 0) : (layout.trackListVisible ? layout.trackListWidth : 0);
        const int room = editor.getWidth() - other - minCentreWidth - 2 * splitterWidth;
        const int lo = isTrackList ? ShellLayout::minTrackListWidth : ShellLayout::minInspectorWidth;
        const int hi = juce::jmax (lo, juce::jmin (isTrackList ? ShellLayout::maxTrackListWidth : ShellLayout::maxInspectorWidth, room));
        const int clamped = juce::jlimit (lo, hi, wanted);
        if (clamped == width) return;
        width = clamped;
        saveLayout();
        editor.resized();
    }

    void updateEmptyState()
    {
        const bool show = emptyState.shouldShow();
        if (show)
        {
            const int room = noteEditor.getHeight() - 24;
            const int h = emptyState.fitTo (room);
            emptyState.setBounds (noteEditor.getBounds().withSizeKeepingCentre (juce::jmin (460, noteEditor.getWidth() - 24), juce::jmin (h, room)));
        }
        emptyState.setVisible (show);
    }

    void layoutMismatchNotice()
    {
        const auto area = noteEditor.getBounds();
        mismatchNotice.setBounds (area.getX() + 12, area.getY() + 8, juce::jmax (0, area.getWidth() - 24), HostMismatchNotice::height);
        mismatchNotice.toFront (false);
    }

    void menusChanged()
    {
        if (usesNativeMenuBar (ctx.standalone)) menuModel.menuItemsChanged();
    }

    void layoutComponents()
    {
        auto r = editor.getLocalBounds();
        if (menuBar != nullptr) menuBar->setBounds (r.removeFromTop (menuBarHeight).reduced (6, 0));
        topBar.setBounds (r.removeFromTop (theme::topBarHeight));
        toolBar.setBounds (r.removeFromTop (theme::toolBarHeight));
        auto status = r.removeFromBottom (StatusBar::height);
        if (! ctx.standalone) status.removeFromRight (ResizeGrip::size); // room for the resize corner
        statusBar.setBounds (status);

        // side panels give way when the window is too narrow for both
        const int room = r.getWidth() - minCentreWidth;
        int trackWidth = layout.trackListVisible ? layout.trackListWidth : 0;
        int inspectorWidth = layout.inspectorVisible ? layout.inspectorWidth : 0;
        if (trackWidth + inspectorWidth + 2 * splitterWidth > room)
        {
            const int over = trackWidth + inspectorWidth + 2 * splitterWidth - room;
            const int fromInspector = juce::jmin (over, juce::jmax (0, inspectorWidth - ShellLayout::minInspectorWidth));
            inspectorWidth -= layout.inspectorVisible ? fromInspector : 0;
            trackWidth = juce::jmax (layout.trackListVisible ? ShellLayout::minTrackListWidth : 0, trackWidth - (over - fromInspector));
        }

        trackList.setVisible (layout.trackListVisible);
        trackListSplitter.setVisible (layout.trackListVisible);
        if (layout.trackListVisible)
        {
            trackList.setBounds (r.removeFromLeft (trackWidth));
            trackListSplitter.setBounds (r.removeFromLeft (splitterWidth));
        }
        inspector.setVisible (layout.inspectorVisible);
        inspectorSplitter.setVisible (layout.inspectorVisible);
        if (layout.inspectorVisible)
        {
            inspector.setBounds (r.removeFromRight (inspectorWidth));
            inspectorSplitter.setBounds (r.removeFromRight (splitterWidth));
        }
        noteEditor.setBounds (r);
        updateEmptyState();
        layoutMismatchNotice();
    }

    // ---- listeners
    void documentChanged (const vm::DocumentChange& change) override
    {
        if (change.kind == vm::DocumentChange::Kind::Reset)
        {
            // another project: its own layout and view options
            layout.load (ctx.session.uiState());
            loadingView = true;
            loadViewOptions (ctx.view, ctx.session.uiState());
            ctx.view.changed();
            loadingView = false;
            editor.resized();
            topBar.refresh();
            toolBar.refresh();
        }
        updateEmptyState();
        if (change.kind != vm::DocumentChange::Kind::Gesture) menusChanged();
    }
    void selectionChanged() override { menusChanged(); }
    void activeTrackChanged() override { menusChanged(); }
    void undoStateChanged() override { menusChanged(); }
    void transportChanged() override { menusChanged(); }
    void projectFileChanged() override { menusChanged(); }
    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        if (! loadingView) saveViewOptions (ctx.view, ctx.session.uiState());
        menusChanged();
    }

    VibeMeloEditor& editor;
    juce::SharedResourcePointer<SharedLookAndFeel> lookAndFeel;
    AppContext ctx;
    ShellLayout layout;
    ShellActions actions;
    MenuModel menuModel;
    std::unique_ptr<juce::MenuBarComponent> menuBar;
    TopBar topBar;
    ToolBar toolBar;
    TrackList trackList;
    NoteEditorPanel noteEditor;
    InspectorPanel inspector;
    StatusBar statusBar;
    HostMismatchNotice mismatchNotice;
    EmptyState emptyState;
    Splitter trackListSplitter, inspectorSplitter;
    juce::TooltipWindow tooltips;
    int dragStartWidth = 0;
    bool loadingView = false;
};

/**
    Keeps a host's key presses going to the editor (R2-03) and writes the key log (KeyFocusLog.h) when it is on.

    A key press only reaches the editor if (1) the OS delivers it to the editor's native view (on macOS: the view
    is the first responder of a key window) and (2) JUCE's keyboard focus is on the editor or one of its children.
    In a host either can be lost without the editor knowing: the host's window resigns key status (JUCE then clears
    its focus), or another view becomes the first responder while JUCE still thinks a component is focused, so that
    a click on that component does not ask the OS for the focus again (Component::takeKeyboardFocus returns early).
    Then every key goes to the host. So, in a host:
    - a click anywhere in the editor moves JUCE's focus into the editor if it is not there, and makes the native
      view the first responder again if it is not;
    - a key that arrives at the wrapper's top-level component without passing the editor (no JUCE focus) is
      offered to the editor where its focus was last (WrapperKeyBridge).
    The editor then keeps its keys (editorOwnsKey, R1-13) and leaves the rest to the host as before.
    Logic with an out-of-process AU can keep every key although all of that is in order (R4-KEYS): after a click
    that follows a key that went elsewhere, nativefocus::FocusRescue takes the next step to win the keys back, and
    when none is left the status bar tells the user how to do it by hand (once per editor). Only for an AU editor in
    Logic's out-of-process service: everywhere else the rescue does not exist.
*/
struct VibeMeloEditor::KeyFocusGuard final : private juce::MouseListener,
                                             private juce::FocusChangeListener,
                                             private juce::KeyListener,
                                             private juce::Timer
{
    KeyFocusGuard (VibeMeloEditor& e, bool inHost)
        : editor (e), hosted (inHost), bridge (e, [this] (const juce::KeyPress& k) { return routeStrayKey (k); })
    {
        // R4-KEYS: only an AU editor in Logic's out-of-process service; everywhere else this stays null (a no-op)
        const bool hostIsLogic = juce::PluginHostType().isLogic() || juce::PluginHostType::hostIdReportedByWrapper.containsIgnoreCase ("logic");
        const auto process = juce::File::getSpecialLocation (juce::File::hostApplicationPath).getFileName();
        if (hosted && rescueApplies (editor.processor.wrapperType == juce::AudioProcessor::wrapperType_AudioUnit, hostIsLogic, process.toStdString()))
            rescue = std::make_unique<nativefocus::FocusRescue> (editor, juce::PluginHostType::hostIdReportedByWrapper);
        bridge.viewIsFirstResponder = [this]
        {
            const bool ours = nativefocus::viewIsFirstResponder (editor);
            if (! ours && keylog::enabled())
                keylog::write ("stray key at the wrapper left alone: the OS sent it to another view; " + state());
            return ours;
        };
        editor.addMouseListener (this, true);
        juce::Desktop::getInstance().addFocusChangeListener (this);
        if (keylog::refresh())
        {
            keylog::write ("---- editor opened: " + juce::String (juce::AudioProcessor::getWrapperTypeDescription (editor.processor.wrapperType))
                           + ", host \"" + juce::String (juce::PluginHostType().getHostDescription()) + "\" (wrapper reports \""
                           + juce::PluginHostType::hostIdReportedByWrapper + "\"), process "
                           + juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName()
                          #ifdef JucePlugin_VersionString
                           + ", VibeMelo " JucePlugin_VersionString
                          #endif
                           + ", " + juce::SystemStats::getJUCEVersion() + ", " + juce::SystemStats::getOperatingSystemName());
            keylog::write (nativefocus::buildInfo());
            startTimer (500);
        }
    }

    ~KeyFocusGuard() override
    {
        rescue.reset();
        stopTimer();
        moveTap (nullptr);
        juce::Desktop::getInstance().removeFocusChangeListener (this);
        editor.removeMouseListener (this);
        if (keylog::enabled()) keylog::write ("---- editor closed");
    }

    /** The editor's parents changed (it went into or out of the wrapper's window). */
    void hierarchyChanged()
    {
        if (hosted) bridge.attach();
        if (keylog::enabled())
            keylog::write ("editor in " + keylog::describe (editor.getParentComponent()) + (editor.isShowing() ? ", showing" : ", not showing")
                           + "; stray keys bridged from " + keylog::describe (bridge.attachedTo(), 1) + "; " + state());
    }

    /** From VibeMeloEditor::keyPressed: a key that came up to the editor and whether it kept it. */
    void editorKey (const juce::KeyPress& key, bool used)
    {
        if (keylog::enabled())
            keylog::write ("editor got " + keylog::describe (key) + ": " + (used ? "used" : "not ours, goes on to the host"));
    }

    void resized()
    {
        if (! keylog::enabled()) return;
        keylog::write ("resized to " + juce::String (editor.getWidth()) + "x" + juce::String (editor.getHeight()) + "; " + state());
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<VibeMeloEditor> (&editor)]
        {
            if (safe != nullptr && safe->keyFocus != nullptr) keylog::write ("after the resize: " + safe->keyFocus->state());
        });
    }

private:
    VibeMeloEditor& editor;
    const bool hosted;
    WrapperKeyBridge bridge;
    std::unique_ptr<nativefocus::FocusRescue> rescue; // an AU in Logic's out-of-process service only
    juce::Component::SafePointer<juce::Component> tapped; // the focused component, while logging
    juce::String lastState;

    juce::String state() const
    {
        auto* peer = editor.getPeer();
        return "JUCE focus " + keylog::describe (juce::Component::getCurrentlyFocusedComponent()) + (editor.hasKeyboardFocus (true) ? " (in this editor)" : "")
               + "; JUCE peer focused " + (peer != nullptr && peer->isFocused() ? "yes" : "no") + "; native: " + nativefocus::describe (editor);
    }

    /** Where a key goes that arrived without JUCE focus: where the focus last was in the editor, else the note canvas. */
    juce::Component* strayKeyTarget() const
    {
        if (auto* peer = editor.getPeer())
            if (auto* last = peer->getLastFocusedSubcomponent(); last != nullptr && (last == &editor || editor.isParentOf (last)) && last->isShowing())
                return last;
        auto& canvas = editor.shell->noteEditor.canvasComponent();
        return canvas.isShowing() ? &canvas : static_cast<juce::Component*> (&editor);
    }

    bool routeStrayKey (const juce::KeyPress& key)
    {
        const juce::String focusBefore = keylog::enabled() ? keylog::describe (juce::Component::getCurrentlyFocusedComponent()) : juce::String();
        auto* target = strayKeyTarget();
        if (target->isShowing()) target->grabKeyboardFocus(); // so that the next key goes the normal way
        const bool used = dispatchKey (target, editor, key);
        if (keylog::enabled())
            keylog::write ("stray " + keylog::describe (key) + " at the wrapper (JUCE focus was " + focusBefore + "): offered to "
                           + keylog::describe (target, 2) + ", " + (used ? "used" : "not ours, goes on to the host"));
        return used;
    }

    /** After a click in the editor: the focus belongs here, for JUCE and for the OS. */
    void claimFocus (const char* why)
    {
        if (! hosted || editor.isCurrentlyBlockedByAnotherModalComponent()) return;
        if (! editor.hasKeyboardFocus (true))
        {
            const auto before = keylog::enabled() ? keylog::describe (juce::Component::getCurrentlyFocusedComponent()) : juce::String();
            strayKeyTarget()->grabKeyboardFocus();
            if (keylog::enabled())
                keylog::write (juce::String (why) + ": JUCE focus was " + before + ", now " + keylog::describe (juce::Component::getCurrentlyFocusedComponent()));
        }
        if (! nativefocus::viewReceivesKeys (editor))
            if (auto* peer = editor.getPeer())
            {
                const auto before = keylog::enabled() ? nativefocus::describe (editor) : juce::String();
                peer->grabFocus();
                if (keylog::enabled()) keylog::write (juce::String (why) + ": native focus was " + before + "; asked for it, now " + nativefocus::describe (editor));
            }
    }

    // ---- MouseListener (JUCE has already moved its focus for the click)
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (keylog::enabled()) keylog::write ("mouse down on " + keylog::describe (e.eventComponent, 2) + "; " + state());
        claimFocus ("mouse down");
    }

    // After resizing with the grip the host has resized its window too. (Not after other clicks: a button acts on
    // mouse up and may have opened a window, e.g. a file chooser, that must keep the focus.)
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.eventComponent != nullptr && e.eventComponent == editor.grip.get()) claimFocus ("resize grip released");
        rescueKeys (e.eventComponent);
    }

    /** After a click: if a key went to Logic since the last click, try the next way to get the keys (R4-KEYS). Not
        behind a dialog or after a click on a control: the click may just have opened a window that must keep the
        focus (FocusRescue checks the native state too). */
    void rescueKeys (juce::Component* clicked)
    {
        if (rescue == nullptr || editor.isCurrentlyBlockedByAnotherModalComponent()) return;
        switch (rescue->afterClick (nativefocus::isControlClick (clicked, editor)))
        {
            case KeyFocusRescue::Step::none:
            case KeyFocusRescue::Step::activationCycle: break; // the window gets its key status back later, by itself
            case KeyFocusRescue::Step::refreshResponder:
            case KeyFocusRescue::Step::orderFrontAndMakeKey: claimFocus ("focus rescue"); break;
            case KeyFocusRescue::Step::showHint: // once per editor, i.e. each time the plugin window is opened
                editor.shell->statusBar.showMessage ("Keys going to Logic instead of VibeMelo? Click another app, then click back into Logic.", 60);
                break;
        }
    }

    // ---- FocusChangeListener (asynchronous)
    void globalFocusChanged (juce::Component* focused) override
    {
        if (! keylog::enabled()) return;
        const bool ours = focused != nullptr && (focused == &editor || editor.isParentOf (focused));
        keylog::write ("JUCE focus -> " + keylog::describe (focused) + (ours ? " (in this editor)" : focused != nullptr ? " (elsewhere)" : ""));
        moveTap (ours ? focused : nullptr);
    }

    // ---- KeyListener on the focused component (logging only): every key JUCE gives to the editor passes here first
    void moveTap (juce::Component* c)
    {
        if (tapped.getComponent() == c) return;
        if (auto* old = tapped.getComponent()) old->removeKeyListener (this);
        tapped = c;
        if (c != nullptr) c->addKeyListener (this);
    }

    bool keyPressed (const juce::KeyPress& key, juce::Component* origin) override
    {
        if (keylog::enabled()) keylog::write ("key " + keylog::describe (key) + " to the focused " + keylog::describe (origin, 2));
        return false;
    }

    // ---- Timer (logging only): changes of the focus state between events
    void timerCallback() override
    {
        if (! keylog::enabled()) return stopTimer();
        auto now = state();
        if (now == lastState) return;
        lastState = now;
        keylog::write ("state: " + now);
    }
};

VibeMeloEditor::VibeMeloEditor (VibeMeloProcessor& p) : AudioProcessorEditor (p)
{
    setComponentID (editorComponentId);
    setOpaque (true);
    setWantsKeyboardFocus (true);
    // before the shell builds its menus and tooltips: they leave out the keys the host takes
    if (! p.isStandalone() || standaloneBridge().previewHostUi) setHostKeys (detectHostKeys());
    shell = std::make_unique<Shell> (*this, p);
    setLookAndFeel (&shell->lookAndFeel->lookAndFeel);
    keyFocus = std::make_unique<KeyFocusGuard> (*this, ! p.isStandalone());

    // The size is remembered per instance in the session's UI state. The standalone's window does the resizing
    // itself. In a host the editor fits the display it opens on, the host may resize it (VST3), and the editor's
    // own grip resizes it (AU hosts like Logic only resize a plugin view through the plugin).
    if (shell->ctx.standalone)
    {
        setResizable (true, false);
        setResizeLimits (ShellLayout::minEditorWidth, ShellLayout::minEditorHeight, 16000, 10000);
        setSize (juce::jmax (ShellLayout::minEditorWidth, shell->layout.editorWidth), juce::jmax (ShellLayout::minEditorHeight, shell->layout.editorHeight));
    }
    else
    {
        const auto limits = EditorSize::forDisplay (openingDisplayArea());
        const auto size = limits.openingSize (shell->layout.editorSizeRemembered, { shell->layout.editorWidth, shell->layout.editorHeight });
        setResizable (true, false);
        setResizeLimits (limits.minW, limits.minH, limits.maxW, limits.maxH);
        auto corner = std::make_unique<ResizeGrip> (this, getConstrainer());
        // the window may have been moved to another display since it opened: resize within the one it is on now
        corner->onDragStart = [this] { fitLimitsToDisplay(); };
        corner->setAlwaysOnTop (true);
        addAndMakeVisible (*corner);
        grip = std::move (corner);
        setSize (size.x, size.y);
    }
}

VibeMeloEditor::~VibeMeloEditor()
{
    setLookAndFeel (nullptr);
    keyFocus.reset();
    grip.reset();
    shell.reset();
}

AppContext& VibeMeloEditor::context() { return shell->ctx; }

void VibeMeloEditor::openFile (const juce::File& file) { shell->actions.openFile (file); }

void VibeMeloEditor::confirmClose (std::function<void (bool)> proceed) { shell->actions.confirmDiscard (std::move (proceed)); }

bool VibeMeloEditor::handleShortcut (const juce::KeyPress& key)
{
    // no shortcuts behind a dialog (file chooser, alert): its keys are not ours
    if (shell == nullptr || isCurrentlyBlockedByAnotherModalComponent()) return false;
   #if ! JUCE_MAC
    if (shell->ctx.standalone && key == juce::KeyPress ('q', juce::ModifierKeys::commandModifier, 0))
    {
        if (auto* app = juce::JUCEApplicationBase::getInstance()) app->systemRequestedQuit();
        return true;
    }
   #endif
    // Our keys are used up even when their command can't run now (Delete with nothing selected): passed on, the
    // host would act on them, e.g. Logic deletes its selected region. Transport keys are ours only while our
    // Play / Stop can run (canRunLocalTransport); otherwise Space etc. go to the host and start its transport.
    if (! editorOwnsKey (key, shell->ctx.commands)) return false;
    if (const auto command = commandForKey (key)) shell->ctx.commands.perform (*command);
    return true;
}

void VibeMeloEditor::fitLimitsToDisplay()
{
    const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds());
    const auto* current = getConstrainer();
    if (display == nullptr || current == nullptr) return;
    const auto limits = EditorSize::forDisplay (display->userArea);
    if (limits.minW != current->getMinimumWidth() || limits.minH != current->getMinimumHeight() || limits.maxW != current->getMaximumWidth()
        || limits.maxH != current->getMaximumHeight())
        setResizeLimits (limits.minW, limits.minH, limits.maxW, limits.maxH);
}

bool VibeMeloEditor::keyPressed (const juce::KeyPress& key)
{
    const bool used = handleShortcut (key);
    if (keyFocus != nullptr) keyFocus->editorKey (key, used);
    return used;
}

void VibeMeloEditor::mouseDown (const juce::MouseEvent&) { grabKeyboardFocus(); }

void VibeMeloEditor::parentHierarchyChanged()
{
    AudioProcessorEditor::parentHierarchyChanged();
    if (keyFocus != nullptr) keyFocus->hierarchyChanged();
    if (isShowing())
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<VibeMeloEditor> (this)]
        {
            if (safe != nullptr && safe->isShowing() && juce::Component::getCurrentlyFocusedComponent() == nullptr) safe->grabKeyboardFocus();
        });
}

void VibeMeloEditor::paint (juce::Graphics& g) { g.fillAll (theme::panel); }

void VibeMeloEditor::paintOverChildren (juce::Graphics& g)
{
    if (! fileDragActive) return;
    g.setColour (theme::accent.withAlpha (0.08f));
    g.fillRect (getLocalBounds());
    g.setColour (theme::accent);
    g.drawRect (getLocalBounds(), 2);
}

void VibeMeloEditor::resized()
{
    if (shell == nullptr) return;
    shell->layoutComponents();
    if (grip != nullptr) grip->setBounds (getLocalBounds().removeFromRight (ResizeGrip::size).removeFromBottom (ResizeGrip::size));
    if (keyFocus != nullptr) keyFocus->resized();
    // remember any size the limits allow (in a host they can be below the standalone's minimum, see EditorSize)
    const auto* limits = getConstrainer();
    if (limits != nullptr && getWidth() >= limits->getMinimumWidth() && getHeight() >= limits->getMinimumHeight()
        && (shell->layout.editorWidth != getWidth() || shell->layout.editorHeight != getHeight()))
    {
        shell->layout.editorWidth = getWidth();
        shell->layout.editorHeight = getHeight();
        shell->saveLayout();
    }
}

bool VibeMeloEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& path : files)
    {
        const juce::File f (path);
        if (ShellActions::isImportableFile (f) || (shell->ctx.standalone && ShellActions::isProjectFile (f))) return true;
    }
    return false;
}

void VibeMeloEditor::fileDragEnter (const juce::StringArray&, int, int)
{
    fileDragActive = true;
    shell->emptyState.setFileDragActive (true);
    repaint();
}

void VibeMeloEditor::fileDragExit (const juce::StringArray&)
{
    fileDragActive = false;
    shell->emptyState.setFileDragActive (false);
    repaint();
}

void VibeMeloEditor::filesDropped (const juce::StringArray& files, int, int)
{
    fileDragExit (files);
    juce::Array<juce::File> audio;
    for (const auto& path : files)
    {
        const juce::File f (path);
        if (ShellActions::isProjectFile (f))
        {
            shell->actions.openFile (f); // a project replaces everything: ignore the rest of the drop
            return;
        }
        audio.add (f);
    }
    shell->actions.importFiles (audio);
}
