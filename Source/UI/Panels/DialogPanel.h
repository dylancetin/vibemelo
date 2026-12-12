// Base of all dialogs of this area: a non-modal floating panel shown inside the editor window (a child of the
// plugin editor, so it works the same in every host and never needs a modal loop). It can be dragged by its
// title bar, closes on Escape, and closes itself when the editor goes away or the project is replaced.
#pragma once
#include "UI/AppContext.h"
#include "UI/Panels/Widgets.h"

namespace vm::ui::panels
{
class DialogPanel : public juce::Component, public SessionListener, private juce::ComponentListener
{
public:
    DialogPanel (AppContext&, juce::String title);
    ~DialogPanel() override;

    /** Ends the dialog (accepted = OK / apply, otherwise cancel). Safe to call from the dialog's own callbacks:
        the panel is removed at once and deleted a moment later. */
    void finish (bool accepted);
    bool isFinished() const { return finished; }
    /** A dialog that must not be replaced by opening another one (an export in progress). */
    virtual bool isBusy() const { return false; }
    /** Identifies the kind of dialog, so that asking for an open one again just brings it to the front. */
    virtual juce::String kind() const = 0;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

    // SessionListener
    void documentChanged (const DocumentChange&) final;

protected:
    /** Called once when the dialog ends, before it is removed: commit or restore here. Use session / engine,
        not ctx: when the editor is being destroyed its AppContext may already be gone. */
    virtual void finishing (bool accepted) { juce::ignoreUnused (accepted); }
    /** Lays out the dialog's own controls in the area between the title bar and the button row. */
    virtual void layoutContent (juce::Rectangle<int> area) = 0;
    /** Document changes other than a project reset (which closes the dialog). */
    virtual void documentUpdated (const DocumentChange&) {}
    /** Return / Escape. The defaults finish the dialog. */
    virtual void okPressed() { finish (true); }
    virtual void cancelPressed() { finish (false); }

    /** Size of the area given to layoutContent. */
    void setContentSize (int width, int height);
    /** Shows the button row. An empty text hides that button. */
    void setButtons (const juce::String& okText, const juce::String& cancelText);
    /** Dim text at the left of the button row. */
    void setFooterText (const juce::String&, juce::Colour = theme::textDim);

    AppContext& ctx;
    Engine& engine;
    Session& session;
    juce::TextButton okButton, cancelButton;

    static constexpr int titleHeight = 34;
    static constexpr int buttonRowHeight = 46;
    static constexpr int margin = 14; // transparent border holding the shadow

private:
    friend struct DialogManager;
    void finishInternal (bool accepted, bool deferDelete);
    void componentBeingDeleted (juce::Component&) override;
    void componentMovedOrResized (juce::Component&, bool, bool) override;
    juce::Rectangle<int> frame() const { return getLocalBounds().reduced (margin); }
    juce::Rectangle<int> closeBox() const;
    void keepInsideParent();

    juce::String title;
    TextLine footer;
    bool finished = false, shown = false, hasButtons = false, closeHover = false, draggingTitle = false;
    int contentW = 320, contentH = 100;
    juce::ComponentDragger dragger;
    juce::Component* host = nullptr;
};

/** Shows a dialog inside the editor that belongs to ctx, below anchor (or centred if anchor is null).
    Any other dialog of that editor is cancelled first; if a busy dialog is open, nothing happens. */
void showDialog (AppContext&, std::unique_ptr<DialogPanel>, juce::Component* anchor);
/** The open dialog of this kind for ctx, or null. */
DialogPanel* findDialog (AppContext&, const juce::String& kind);
void closeDialogs();

/** Components of this area that live in the editor announce themselves, so that a dialog asked for without an
    anchor can still find the editor it belongs to. */
void addHostHint (AppContext&, juce::Component&);
void removeHostHint (juce::Component&);
} // namespace vm::ui::panels
