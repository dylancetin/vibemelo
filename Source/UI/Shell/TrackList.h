// Track list: one row per track (colour, name, mute, solo, reference, level, analysis progress), selection of
// the active track, rename in place, context menu, drag to reorder, and the add-track button.
#pragma once
#include "UI/Shell/ShellActions.h"
#include "UI/Shell/Widgets.h"

namespace vm::ui
{
class TrackList : public juce::Component, private SessionListener
{
public:
    TrackList (AppContext&, ShellActions&);
    ~TrackList() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override { returnFocusToEditor (*this); }

    /** Starts renaming a track in place. */
    void renameTrack (TrackId);

private:
    class Row;
    class Content;
    friend class Row;

    void documentChanged (const DocumentChange&) override;
    void activeTrackChanged() override;
    void analysisProgressChanged() override;

    void rebuild();
    void updateContentSize();
    void showTrackMenu (TrackId, juce::Component* target);
    // reorder drag, in content coordinates
    void dragRow (TrackId, int contentY);
    void dropRow (TrackId);
    int gapAt (int contentY) const;

    AppContext& ctx;
    ShellActions& actions;
    IconButton addButton { Icon::Plus };
    juce::Viewport viewport;
    std::unique_ptr<Content> content;
    std::vector<std::unique_ptr<Row>> rows;
    int dropGap = -1;
    TrackId draggedTrack = 0;
};
} // namespace vm::ui
