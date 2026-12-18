#include "PluginEditor.h"
#include "UI/NoteEditor/NoteEditorPanel.h"
#include "UI/Panels/Dialogs.h"
#include "UI/Panels/InspectorPanel.h"
#include "UI/Shell/MenuModel.h"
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
            const int h = ctx.standalone ? 228 : 296;
            emptyState.setBounds (noteEditor.getBounds().withSizeKeepingCentre (juce::jmin (460, noteEditor.getWidth() - 24),
                                                                              juce::jmin (h, noteEditor.getHeight() - 24)));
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
        if (! ctx.standalone) status.removeFromRight (16); // room for the host window's resize corner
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

VibeMeloEditor::VibeMeloEditor (VibeMeloProcessor& p) : AudioProcessorEditor (p)
{
    setComponentID (editorComponentId);
    setOpaque (true);
    setWantsKeyboardFocus (true);
    shell = std::make_unique<Shell> (*this, p);
    setLookAndFeel (&shell->lookAndFeel->lookAndFeel);

    // In a host the window is resized through the editor (the size is remembered per instance in the session's
    // UI state); the standalone's window does the resizing itself.
    const bool standalone = shell->ctx.standalone;
    setResizable (true, ! standalone);
    setResizeLimits (ShellLayout::minEditorWidth, ShellLayout::minEditorHeight, 16000, 10000);
    setSize (shell->layout.editorWidth, shell->layout.editorHeight);
}

VibeMeloEditor::~VibeMeloEditor()
{
    setLookAndFeel (nullptr);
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
    if (const auto command = commandForKey (key)) return shell->ctx.commands.perform (*command);
    return false;
}

bool VibeMeloEditor::keyPressed (const juce::KeyPress& key) { return handleShortcut (key); }

void VibeMeloEditor::mouseDown (const juce::MouseEvent&) { grabKeyboardFocus(); }

void VibeMeloEditor::parentHierarchyChanged()
{
    AudioProcessorEditor::parentHierarchyChanged();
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
    if (getWidth() >= ShellLayout::minEditorWidth && getHeight() >= ShellLayout::minEditorHeight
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
