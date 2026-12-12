#include "TrackList.h"
#include "UI/Shell/MenuModel.h"

namespace vm::ui
{
namespace
{
constexpr int headerHeight = 32;
constexpr int rowHeight = theme::trackRowHeight;

const char* const colourNames[] { "Teal", "Blue", "Violet", "Pink", "Amber", "Green", "Orange", "Slate" };

std::unique_ptr<juce::Drawable> swatch (juce::Colour colour)
{
    auto d = std::make_unique<juce::DrawablePath>();
    juce::Path p;
    p.addEllipse (0.0f, 0.0f, 12.0f, 12.0f);
    d->setPath (p);
    d->setFill (colour);
    return d;
}

const char* algorithmName (Algorithm a)
{
    switch (a)
    {
        case Algorithm::Melodic: return "Melodic";
        case Algorithm::Percussive: return "Percussive";
        case Algorithm::Universal: return "Universal";
    }
    return "";
}
} // namespace

// ---- Row -------------------------------------------------------------------------------------------

class TrackList::Row : public juce::Component, public juce::SettableTooltipClient
{
public:
    Row (TrackList& o, TrackId trackId) : owner (o), ctx (o.ctx), id (trackId)
    {
        mute.setTooltip ("Mute track");
        mute.setOnColour (theme::warn);
        mute.onClick = [this] { setFlag ("Mute Track", "Unmute Track", &Track::mute, [] (Document& d, TrackId t, bool v) { return edit::setTrackMute (d, t, v); }); };
        solo.setTooltip ("Solo track. Hold Alt to solo this track alone.");
        solo.onClick = [this]
        {
            const bool exclusive = juce::ModifierKeys::getCurrentModifiers().isAltDown();
            setFlag ("Solo Track", "Unsolo Track", &Track::solo, [exclusive] (Document& d, TrackId t, bool v) { return edit::setTrackSolo (d, t, v, exclusive); });
        };
        reference.setTooltip ("Show this track's notes as a reference while another track is edited");
        reference.setIconSize (15.0f);
        reference.onClick = [this]
        {
            setFlag ("Show as Reference", "Hide Reference", &Track::showAsReference,
                     [] (Document& d, TrackId t, bool v) { return edit::setTrackShownAsReference (d, t, v); });
        };
        for (auto* b : { &mute, &solo, &reference }) addAndMakeVisible (*b);

        level.setSliderStyle (juce::Slider::LinearHorizontal);
        level.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        level.setRange (-48.0, 12.0, 0.1);
        level.setSkewFactorFromMidPoint (-9.0);
        level.setDoubleClickReturnValue (true, 0.0);
        level.setPopupDisplayEnabled (true, false, nullptr);
        level.setTextValueSuffix (" dB");
        level.setWantsKeyboardFocus (false);
        level.setMouseClickGrabsKeyboardFocus (false);
        level.setTooltip ("Track level. Double-click to reset to 0 dB.");
        level.onDragStart = [this]
        {
            dragging = true;
            ctx.session.beginGesture ("Track Level");
        };
        level.onValueChange = [this]
        {
            const float db = float (level.getValue());
            if (dragging)
                ctx.session.updateGesture ([this, db] (Document& d)
                {
                    edit::setTrackGain (d, id, db);
                    return RenderRanges();
                });
            else
                owner.actions.editDocument ("Track Level", [this, db] (Document& d) { return edit::setTrackGain (d, id, db); });
        };
        level.onDragEnd = [this]
        {
            dragging = false;
            ctx.session.endGesture();
        };
        addAndMakeVisible (level);
        update();
    }

    TrackId trackId() const { return id; }

    void update()
    {
        const auto* track = ctx.session.document().findTrack (id);
        if (track == nullptr) return;
        mute.setToggleState (track->mute, juce::dontSendNotification);
        solo.setToggleState (track->solo, juce::dontSendNotification);
        reference.setToggleState (track->showAsReference, juce::dontSendNotification);
        if (! dragging && ! level.isMouseButtonDown()) level.setValue (track->gainDb, juce::dontSendNotification);

        busy = ctx.engine.isTrackBusy (id);
        progress = 0.0f;
        if (busy)
            for (const auto& job : ctx.engine.jobs())
                if (job.track == id) progress = job.stage == JobInfo::Stage::Queued ? 0.0f : job.progress;
        setTooltip (juce::String (track->name) + "\n" + algorithmName (track->algorithm) + (busy ? ", analysing" : "") + ", "
                    + juce::String (int (track->notes.size())) + " notes");
        repaint();
    }

    void beginRename()
    {
        const auto* track = ctx.session.document().findTrack (id);
        if (track == nullptr || editor != nullptr) return;
        editor = std::make_unique<juce::TextEditor>();
        editor->setFont (theme::font (13.0f));
        editor->setIndents (4, 2);
        editor->setText (juce::String (track->name), false);
        editor->setSelectAllWhenFocused (true);
        editor->onReturnKey = [this] { endRename (true, true); };
        editor->onEscapeKey = [this] { endRename (false, true); };
        editor->onFocusLost = [this] { endRename (true, false); };
        addAndMakeVisible (*editor);
        resized();
        editor->grabKeyboardFocus();
    }

    void paint (juce::Graphics& g) override
    {
        const auto* track = ctx.session.document().findTrack (id);
        if (track == nullptr) return;
        const bool active = ctx.session.activeTrackId() == id;
        const auto bounds = getLocalBounds();

        if (active)
        {
            g.setColour (theme::panelRaised);
            g.fillRect (bounds);
        }
        else if (isMouseOver (true))
        {
            g.setColour (theme::panelRaised.withAlpha (0.5f));
            g.fillRect (bounds);
        }
        const auto colour = juce::Colour (track->colour);
        g.setColour (colour.withAlpha (active ? 1.0f : 0.5f));
        g.fillRoundedRectangle (4.0f, 7.0f, 3.0f, float (getHeight()) - 14.0f, 1.5f);

        if (editor == nullptr)
        {
            const bool audible = edit::isTrackAudible (ctx.session.document(), id);
            g.setColour (! audible ? theme::textFaint : (active ? theme::text : theme::textDim));
            g.setFont (theme::font (13.0f, active));
            g.drawText (juce::String (track->name), nameArea, juce::Justification::centredLeft, true);
        }

        g.setColour (theme::outline.withAlpha (0.6f));
        g.fillRect (0, getHeight() - 1, getWidth(), 1);
        if (busy)
        {
            g.setColour (theme::control);
            g.fillRect (0, getHeight() - 2, getWidth(), 2);
            g.setColour (theme::accent);
            g.fillRect (0, getHeight() - 2, juce::jmax (6, juce::roundToInt (float (getWidth()) * progress)), 2);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().withTrimmedLeft (14).withTrimmedRight (8);
        auto top = r.removeFromTop (27).withTrimmedTop (5);
        const int button = 21;
        reference.setBounds (top.removeFromRight (button).withSizeKeepingCentre (button, button));
        top.removeFromRight (2);
        solo.setBounds (top.removeFromRight (button).withSizeKeepingCentre (button, button));
        top.removeFromRight (2);
        mute.setBounds (top.removeFromRight (button).withSizeKeepingCentre (button, button));
        top.removeFromRight (6);
        nameArea = top;
        if (editor != nullptr) editor->setBounds (nameArea.expanded (4, 1));
        level.setBounds (r.withTrimmedBottom (3).withTrimmedLeft (-4).withTrimmedRight (-2));
    }

    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        returnFocusToEditor (*this);
        ctx.session.setActiveTrack (id);
        reordering = false;
        if (e.mods.isPopupMenu()) owner.showTrackMenu (id, nullptr);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) return;
        if (! reordering && std::abs (e.getDistanceFromDragStartY()) < 6) return;
        reordering = true;
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        owner.dragRow (id, getY() + e.getPosition().y);
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (! reordering) return;
        reordering = false;
        setMouseCursor (juce::MouseCursor::NormalCursor);
        owner.dropRow (id);
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (nameArea.contains (e.getPosition())) beginRename();
    }

private:
    void setFlag (const char* onName, const char* offName, bool Track::* field, const std::function<edit::EditResult (Document&, TrackId, bool)>& set)
    {
        const auto* track = ctx.session.document().findTrack (id);
        if (track == nullptr) return;
        const bool value = ! (track->*field);
        owner.actions.editDocument (value ? onName : offName, [&] (Document& d) { return set (d, id, value); });
    }

    void endRename (bool commit, bool refocus)
    {
        if (editor == nullptr) return;
        auto ed = std::move (editor);
        const auto text = ed->getText().trim();
        ed->onFocusLost = nullptr;
        removeChildComponent (ed.get());
        juce::MessageManager::callAsync ([e = std::shared_ptr<juce::TextEditor> (std::move (ed))] {});
        if (commit && text.isNotEmpty())
            owner.actions.editDocument ("Rename Track", [&] (Document& d) { return edit::renameTrack (d, id, text.toStdString()); });
        repaint();
        if (refocus) returnFocusToEditor (*this);
    }

    TrackList& owner;
    AppContext& ctx;
    TrackId id;
    IconButton mute { Icon::None, "M" }, solo { Icon::None, "S" }, reference { Icon::Reference };
    juce::Slider level;
    juce::Rectangle<int> nameArea;
    std::unique_ptr<juce::TextEditor> editor;
    bool dragging = false, reordering = false, busy = false;
    float progress = 0.0f;
};

// ---- Content ---------------------------------------------------------------------------------------

/** The scrolled area: the rows, imports that have no track yet, the drop indicator and the empty hint. */
class TrackList::Content : public juce::Component
{
public:
    explicit Content (TrackList& o) : owner (o) {}

    void paint (juce::Graphics& g) override
    {
        int y = int (owner.rows.size()) * rowHeight;
        for (const auto& job : owner.ctx.engine.jobs())
        {
            if (job.track != 0 || job.kind != JobInfo::Kind::Import) continue;
            const auto row = juce::Rectangle<int> (0, y, getWidth(), rowHeight);
            g.setColour (theme::textDim);
            g.setFont (theme::font (13.0f));
            g.drawText (job.name, row.withTrimmedLeft (14).withTrimmedRight (10).removeFromTop (27).withTrimmedTop (5), juce::Justification::centredLeft, true);
            g.setColour (theme::textFaint);
            g.setFont (theme::font (11.0f));
            g.drawText (job.stage == JobInfo::Stage::Queued ? "Waiting" : "Loading audio",
                        row.withTrimmedLeft (14).withTrimmedRight (10).removeFromBottom (19).withTrimmedBottom (5), juce::Justification::centredLeft, true);
            g.setColour (theme::control);
            g.fillRect (0, row.getBottom() - 2, getWidth(), 2);
            g.setColour (theme::accent);
            g.fillRect (0, row.getBottom() - 2, juce::jmax (6, juce::roundToInt (float (getWidth()) * job.progress)), 2);
            y += rowHeight;
        }

        if (y == 0)
        {
            auto area = getLocalBounds().reduced (18, 0).withTrimmedTop (26);
            drawIcon (g, Icon::Drop, area.removeFromTop (30).toFloat().withSizeKeepingCentre (26.0f, 26.0f), theme::textFaint);
            area.removeFromTop (10);
            g.setColour (theme::textDim);
            g.setFont (theme::font (12.5f));
            g.drawFittedText (owner.ctx.standalone ? "No tracks yet.\nDrop audio files here or press + to import." : "No tracks yet.\nTransfer audio from your host, or drop audio files here.",
                              area.removeFromTop (70), juce::Justification::centredTop, 4);
        }

        if (owner.dropGap >= 0)
        {
            const int lineY = juce::jlimit (1, juce::jmax (1, getHeight() - 2), owner.dropGap * rowHeight);
            g.setColour (theme::accent);
            g.fillRoundedRectangle (4.0f, float (lineY) - 1.0f, float (getWidth()) - 8.0f, 2.0f, 1.0f);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        returnFocusToEditor (*this);
        if (! e.mods.isPopupMenu()) return;
        juce::PopupMenu m;
        MenuModel::addCommand (m, owner.ctx.commands, Command::AddTrack);
        m.showMenuAsync (juce::PopupMenu::Options().withParentComponent (nullptr));
    }

private:
    TrackList& owner;
};

// ---- TrackList -------------------------------------------------------------------------------------

TrackList::TrackList (AppContext& c, ShellActions& a) : ctx (c), actions (a)
{
    addButton.bind (ctx.commands, Command::AddTrack);
    addButton.setIconSize (14.0f);
    addButton.setFilled (true);
    addAndMakeVisible (addButton);

    content = std::make_unique<Content> (*this);
    viewport.setViewedComponent (content.get(), false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    addAndMakeVisible (viewport);

    ctx.session.addListener (this);
    rebuild();
}

TrackList::~TrackList()
{
    ctx.session.removeListener (this);
    viewport.setViewedComponent (nullptr, false);
}

void TrackList::paint (juce::Graphics& g)
{
    g.fillAll (theme::panel);
    g.setColour (theme::textFaint);
    g.setFont (theme::font (10.5f, true));
    auto header = getLocalBounds().removeFromTop (headerHeight).withTrimmedLeft (14);
    g.drawText ("TRACKS", header, juce::Justification::centredLeft, false);
    const int count = int (ctx.session.document().tracks.size());
    if (count > 0)
    {
        g.setFont (theme::font (10.5f));
        g.drawText (juce::String (count), header.withTrimmedLeft (52), juce::Justification::centredLeft, false);
    }
    drawHairline (g, getLocalBounds().withTop (headerHeight - 1).withHeight (1), false);
}

void TrackList::resized()
{
    auto r = getLocalBounds();
    auto header = r.removeFromTop (headerHeight);
    addButton.setBounds (header.removeFromRight (34).withSizeKeepingCentre (22, 22));
    viewport.setBounds (r);
    updateContentSize();
}

void TrackList::updateContentSize()
{
    int pending = 0;
    for (const auto& job : ctx.engine.jobs())
        if (job.track == 0 && job.kind == JobInfo::Kind::Import) ++pending;
    const int needed = (int (rows.size()) + pending) * rowHeight;
    const bool scrolls = needed > viewport.getHeight();
    const int width = viewport.getWidth() - (scrolls ? viewport.getScrollBarThickness() : 0);
    content->setSize (juce::jmax (0, width), juce::jmax (needed, viewport.getHeight()));
    for (std::size_t i = 0; i < rows.size(); ++i) rows[i]->setBounds (0, int (i) * rowHeight, content->getWidth(), rowHeight);
}

void TrackList::rebuild()
{
    // Keep the row objects of tracks that still exist: a rebuild may be triggered from inside a row's own callback.
    std::vector<std::unique_ptr<Row>> old = std::move (rows);
    rows.clear();
    for (const auto& track : ctx.session.document().tracks)
    {
        std::unique_ptr<Row> row;
        for (auto& candidate : old)
            if (candidate != nullptr && candidate->trackId() == track.id) row = std::move (candidate);
        if (row == nullptr)
        {
            row = std::make_unique<Row> (*this, track.id);
            content->addAndMakeVisible (*row);
        }
        row->update();
        rows.push_back (std::move (row));
    }
    updateContentSize();
    content->repaint();
    repaint();
}

void TrackList::documentChanged (const DocumentChange& change)
{
    const auto& tracks = ctx.session.document().tracks;
    bool sameRows = tracks.size() == rows.size();
    for (std::size_t i = 0; sameRows && i < rows.size(); ++i) sameRows = rows[i]->trackId() == tracks[i].id;
    if (! sameRows) rebuild();
    else if (change.kind != DocumentChange::Kind::Gesture || change.trackPropertiesChanged)
        for (auto& row : rows) row->update();
}

void TrackList::activeTrackChanged()
{
    for (auto& row : rows) row->repaint();
}

void TrackList::analysisProgressChanged()
{
    for (auto& row : rows) row->update();
    updateContentSize();
    content->repaint();
}

void TrackList::renameTrack (TrackId id)
{
    for (auto& row : rows)
        if (row->trackId() == id) row->beginRename();
}

void TrackList::showTrackMenu (TrackId id, juce::Component* target)
{
    const auto* track = ctx.session.document().findTrack (id);
    if (track == nullptr) return;
    juce::PopupMenu m;
    m.addItem ("Rename", [this, id] { renameTrack (id); });

    juce::PopupMenu colours;
    for (std::size_t i = 0; i < theme::trackColours.size(); ++i)
    {
        const auto colour = theme::trackColours[i];
        juce::PopupMenu::Item item (colourNames[i]);
        item.itemID = 100 + int (i);
        item.image = swatch (colour);
        item.isTicked = false;
        item.colour = track->colour == colour.getARGB() ? theme::accent : theme::text;
        item.action = [this, id, argb = colour.getARGB()] { actions.editDocument ("Track Colour", [&] (Document& d) { return edit::setTrackColour (d, id, argb); }); };
        colours.addItem (std::move (item));
    }
    m.addSubMenu ("Colour", colours);

    juce::PopupMenu algorithms;
    const bool canAnalyse = track->audio != nullptr && ! ctx.engine.isTrackBusy (id);
    for (const auto algorithm : { Algorithm::Melodic, Algorithm::Percussive, Algorithm::Universal })
        algorithms.addItem (algorithmName (algorithm), canAnalyse, track->algorithm == algorithm, [this, id, algorithm]
        {
            const auto* t = ctx.session.document().findTrack (id);
            if (t != nullptr && t->algorithm != algorithm) ctx.engine.reanalyse (id, algorithm);
        });
    m.addSubMenu ("Algorithm", algorithms);

    m.addSeparator();
    m.addItem ("Mute", true, track->mute, [this, id, value = ! track->mute]
    {
        actions.editDocument (value ? "Mute Track" : "Unmute Track", [&] (Document& d) { return edit::setTrackMute (d, id, value); });
    });
    m.addItem ("Solo", true, track->solo, [this, id, value = ! track->solo]
    {
        actions.editDocument (value ? "Solo Track" : "Unsolo Track", [&] (Document& d) { return edit::setTrackSolo (d, id, value); });
    });
    m.addItem ("Show as Reference", true, track->showAsReference, [this, id, value = ! track->showAsReference]
    {
        actions.editDocument (value ? "Show as Reference" : "Hide Reference", [&] (Document& d) { return edit::setTrackShownAsReference (d, id, value); });
    });
    m.addSeparator();
    m.addItem ("Remove Track", [this, id] { actions.removeTrack (id); });

    auto options = juce::PopupMenu::Options();
    if (target != nullptr) options = options.withTargetComponent (target);
    m.showMenuAsync (options);
}

int TrackList::gapAt (int contentY) const
{
    return juce::jlimit (0, int (rows.size()), (contentY + rowHeight / 2) / rowHeight);
}

void TrackList::dragRow (TrackId id, int contentY)
{
    draggedTrack = id;
    const int gap = gapAt (contentY);
    if (gap != dropGap)
    {
        dropGap = gap;
        content->repaint();
    }
}

void TrackList::dropRow (TrackId id)
{
    const int gap = dropGap;
    dropGap = -1;
    draggedTrack = 0;
    content->repaint();
    const int index = edit::trackIndex (ctx.session.document(), id);
    if (gap < 0 || index < 0) return;
    const int target = gap > index ? gap - 1 : gap;
    if (target == index) return;
    actions.editDocument ("Reorder Tracks", [&] (Document& d) { return edit::moveTrack (d, id, target); });
}
} // namespace vm::ui
