#include "DialogPanel.h"
#include <juce_audio_processors/juce_audio_processors.h>

namespace vm::ui::panels
{
struct DialogManager
{
    struct Hint
    {
        AppContext* ctx = nullptr;
        juce::Component* component = nullptr;
    };
    std::vector<std::unique_ptr<DialogPanel>> open;
    std::vector<Hint> hints;

    static DialogManager& get()
    {
        static DialogManager m;
        return m;
    }

    static DialogPanel* find (AppContext&, const juce::String& kind);
    static void show (AppContext&, std::unique_ptr<DialogPanel>, juce::Component* anchor);
    static void closeAll();

    static juce::Component* editorIn (juce::Component* c, int depth)
    {
        if (c == nullptr) return nullptr;
        if (dynamic_cast<juce::AudioProcessorEditor*> (c) != nullptr) return c;
        if (depth <= 0) return nullptr;
        for (auto* child : c->getChildren())
            if (auto* found = editorIn (child, depth - 1)) return found;
        return nullptr;
    }

    /** The component dialogs are added to: the plugin editor around start, else its top-level component. */
    juce::Component* hostFor (AppContext& ctx, juce::Component* start) const
    {
        if (start == nullptr)
            for (const auto& h : hints)
                if (h.ctx == &ctx && h.component->getTopLevelComponent() != h.component)
                {
                    start = h.component;
                    break;
                }
        if (start != nullptr)
        {
            for (auto* c = start; c != nullptr; c = c->getParentComponent())
                if (dynamic_cast<juce::AudioProcessorEditor*> (c) != nullptr) return c;
            return start->getTopLevelComponent();
        }
        auto& desktop = juce::Desktop::getInstance();
        for (int i = desktop.getNumComponents(); --i >= 0;)
            if (auto* found = editorIn (desktop.getComponent (i), 4)) return found;
        return nullptr;
    }
};

// ---- DialogPanel -----------------------------------------------------------------------------------------

DialogPanel::DialogPanel (AppContext& c, juce::String t) : ctx (c), engine (c.engine), session (c.session), title (std::move (t))
{
    setOpaque (false);
    setWantsKeyboardFocus (true);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer); // Tab stays inside the panel
    setAlwaysOnTop (true);
    addChildComponent (okButton);
    addChildComponent (cancelButton);
    addChildComponent (footer);
    footer.fontSize = 12.0f;
    stylePrimary (okButton);
    okButton.onClick = [this] { okPressed(); };
    cancelButton.onClick = [this] { cancelPressed(); };
    session.addListener (this);
}

DialogPanel::~DialogPanel()
{
    // A panel deleted without finish() (never shown) still has to let go of the session.
    if (! finished) session.removeListener (this);
}

void DialogPanel::setContentSize (int width, int height)
{
    contentW = width;
    contentH = height;
    setSize (width + 2 * margin, height + titleHeight + (hasButtons ? buttonRowHeight : 0) + 2 * margin);
    keepInsideParent();
    resized();
}

void DialogPanel::setButtons (const juce::String& okText, const juce::String& cancelText)
{
    hasButtons = okText.isNotEmpty() || cancelText.isNotEmpty();
    okButton.setButtonText (okText);
    cancelButton.setButtonText (cancelText);
    okButton.setVisible (okText.isNotEmpty());
    cancelButton.setVisible (cancelText.isNotEmpty());
    footer.setVisible (hasButtons);
    setContentSize (contentW, contentH);
}

void DialogPanel::setFooterText (const juce::String& t, juce::Colour c) { footer.setText (t, c); }

juce::Rectangle<int> DialogPanel::closeBox() const
{
    return frame().removeFromTop (titleHeight).removeFromRight (titleHeight).reduced (7);
}

void DialogPanel::paint (juce::Graphics& g)
{
    const auto f = frame();
    juce::DropShadow (juce::Colours::black.withAlpha (0.55f), margin, { 0, 3 }).drawForRectangle (g, f);

    const auto body = f.toFloat();
    g.setColour (theme::popup);
    g.fillRoundedRectangle (body, 7.0f);

    juce::Path top;
    top.addRoundedRectangle (body.getX(), body.getY(), body.getWidth(), float (titleHeight), 7.0f, 7.0f, true, true, false, false);
    g.setColour (theme::panelRaised);
    g.fillPath (top);
    g.setColour (theme::outline);
    g.fillRect (f.getX(), f.getY() + titleHeight - 1, f.getWidth(), 1);
    if (hasButtons) g.fillRect (f.getX() + 14, f.getBottom() - buttonRowHeight, f.getWidth() - 28, 1);

    g.setColour (theme::controlActive);
    g.drawRoundedRectangle (body.reduced (0.5f), 7.0f, 1.0f);

    g.setFont (theme::font (13.5f, true));
    g.setColour (theme::text);
    g.drawText (title, f.getX() + 14, f.getY(), f.getWidth() - titleHeight - 14, titleHeight - 1, juce::Justification::centredLeft, true);

    const auto cb = closeBox().toFloat();
    if (closeHover)
    {
        g.setColour (theme::controlHover);
        g.fillRoundedRectangle (cb, 4.0f);
    }
    const auto x = cb.reduced (6.0f);
    g.setColour (closeHover ? theme::text : theme::textDim);
    g.drawLine (x.getX(), x.getY(), x.getRight(), x.getBottom(), 1.5f);
    g.drawLine (x.getRight(), x.getY(), x.getX(), x.getBottom(), 1.5f);
}

void DialogPanel::resized()
{
    auto f = frame();
    f.removeFromTop (titleHeight);
    if (hasButtons)
    {
        auto row = f.removeFromBottom (buttonRowHeight).reduced (14, 0);
        row.removeFromTop (11);
        row.removeFromBottom (11);
        if (okButton.isVisible())
        {
            okButton.setBounds (row.removeFromRight (84));
            row.removeFromRight (8);
        }
        if (cancelButton.isVisible())
        {
            cancelButton.setBounds (row.removeFromRight (84));
            row.removeFromRight (12);
        }
        footer.setBounds (row);
    }
    if (shown) layoutContent (f); // not while the subclass is still being constructed
}

bool DialogPanel::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::escapeKey)
    {
        cancelPressed();
        return true;
    }
    if (k == juce::KeyPress::returnKey)
    {
        if (! okButton.isVisible() || okButton.isEnabled()) okPressed();
        return true;
    }
    return false;
}

void DialogPanel::mouseDown (const juce::MouseEvent& e)
{
    toFront (true);
    draggingTitle = false;
    if (closeBox().contains (e.getPosition())) return;
    if (frame().removeFromTop (titleHeight).contains (e.getPosition()))
    {
        draggingTitle = true;
        dragger.startDraggingComponent (this, e);
    }
}

void DialogPanel::mouseDrag (const juce::MouseEvent& e)
{
    if (! draggingTitle) return;
    dragger.dragComponent (this, e, nullptr);
    keepInsideParent();
}

void DialogPanel::mouseUp (const juce::MouseEvent& e)
{
    if (! draggingTitle && e.mouseWasClicked() && closeBox().contains (e.getPosition())) cancelPressed();
    draggingTitle = false;
}

void DialogPanel::mouseMove (const juce::MouseEvent& e)
{
    const bool over = closeBox().contains (e.getPosition());
    if (over != closeHover)
    {
        closeHover = over;
        repaint();
    }
}

void DialogPanel::mouseExit (const juce::MouseEvent&)
{
    if (closeHover)
    {
        closeHover = false;
        repaint();
    }
}

void DialogPanel::keepInsideParent()
{
    auto* p = getParentComponent();
    if (p == nullptr) return;
    // The shadow margin may hang over the edge; the frame itself stays inside.
    const auto limits = p->getLocalBounds().expanded (margin - 2);
    auto b = getBounds();
    b.setPosition (juce::jlimit (limits.getX(), juce::jmax (limits.getX(), limits.getRight() - b.getWidth()), b.getX()),
                   juce::jlimit (limits.getY(), juce::jmax (limits.getY(), limits.getBottom() - b.getHeight()), b.getY()));
    setBounds (b);
}

void DialogPanel::componentBeingDeleted (juce::Component& c)
{
    if (&c == host) finishInternal (false, false);
}

void DialogPanel::componentMovedOrResized (juce::Component&, bool, bool wasResized)
{
    if (wasResized) keepInsideParent();
}

void DialogPanel::documentChanged (const DocumentChange& change)
{
    if (finished) return;
    if (change.kind == DocumentChange::Kind::Reset && ! isBusy())
    {
        finish (false);
        return;
    }
    documentUpdated (change);
}

void DialogPanel::finish (bool accepted) { finishInternal (accepted, true); }

void DialogPanel::finishInternal (bool accepted, bool deferDelete)
{
    if (finished) return;
    finished = true;
    finishing (accepted);
    session.removeListener (this);
    if (host != nullptr)
    {
        host->removeComponentListener (this);
        host->removeChildComponent (this);
        host = nullptr;
    }
    auto& open = DialogManager::get().open;
    for (auto it = open.begin(); it != open.end(); ++it)
        if (it->get() == this)
        {
            std::shared_ptr<DialogPanel> dying (it->release());
            open.erase (it);
            // From here on the panel touches neither the session nor the editor, so it may outlive both.
            if (deferDelete) juce::MessageManager::callAsync ([dying] {});
            break; // not deferred: deleted when `dying` goes out of scope
        }
}

// ---- manager ---------------------------------------------------------------------------------------------

DialogPanel* DialogManager::find (AppContext& ctx, const juce::String& kind)
{
    for (auto& d : DialogManager::get().open)
        if (&d->ctx == &ctx && d->kind() == kind) return d.get();
    return nullptr;
}

void DialogManager::show (AppContext& ctx, std::unique_ptr<DialogPanel> panel, juce::Component* anchor)
{
    auto& m = DialogManager::get();
    auto* host = m.hostFor (ctx, anchor);
    if (host == nullptr || panel == nullptr) return;

    for (auto& d : m.open)
        if (&d->ctx == &ctx && d->isBusy())
        {
            d->toFront (true);
            return;
        }
    for (;;)
    {
        DialogPanel* other = nullptr;
        for (auto& d : m.open)
            if (&d->ctx == &ctx) other = d.get();
        if (other == nullptr) break;
        other->finishInternal (false, true);
    }

    auto* p = panel.get();
    m.open.push_back (std::move (panel));
    p->host = host;
    p->shown = true;
    p->resized();
    host->addAndMakeVisible (p);
    host->addComponentListener (p);

    juce::Point<int> pos;
    if (anchor != nullptr && anchor->isShowing() && (host == anchor || host->isParentOf (anchor)))
    {
        const auto a = host->getLocalArea (anchor, anchor->getLocalBounds());
        pos = { a.getX() - DialogPanel::margin, a.getBottom() + 4 - DialogPanel::margin };
        if (pos.y + p->getHeight() > host->getHeight() + DialogPanel::margin) // no room below: beside the anchor
            pos = { a.getRight() + 4 - DialogPanel::margin, a.getY() - DialogPanel::margin };
    }
    else
        pos = { (host->getWidth() - p->getWidth()) / 2, juce::jmax (0, (host->getHeight() - p->getHeight()) * 2 / 5) };
    p->setTopLeftPosition (pos);
    p->keepInsideParent();
    p->toFront (true);
    p->grabKeyboardFocus();
}

void DialogManager::closeAll()
{
    auto& open = DialogManager::get().open;
    while (! open.empty()) open.back()->finishInternal (false, false);
}

DialogPanel* findDialog (AppContext& ctx, const juce::String& kind) { return DialogManager::find (ctx, kind); }
void showDialog (AppContext& ctx, std::unique_ptr<DialogPanel> panel, juce::Component* anchor) { DialogManager::show (ctx, std::move (panel), anchor); }
void closeDialogs() { DialogManager::closeAll(); }

void addHostHint (AppContext& ctx, juce::Component& c) { DialogManager::get().hints.push_back ({ &ctx, &c }); }

void removeHostHint (juce::Component& c)
{
    auto& hints = DialogManager::get().hints;
    hints.erase (std::remove_if (hints.begin(), hints.end(), [&c] (const DialogManager::Hint& h) { return h.component == &c; }), hints.end());
}
} // namespace vm::ui::panels
