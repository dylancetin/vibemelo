#include "ShellLayout.h"

namespace vm::ui
{
namespace
{
const juce::Identifier shellId ("Shell");

juce::ValueTree shellTree (juce::ValueTree& ui)
{
    auto t = ui.getChildWithName (shellId);
    if (! t.isValid())
    {
        t = juce::ValueTree (shellId);
        ui.appendChild (t, nullptr);
    }
    return t;
}

/** Sets a property only when it differs, so unchanged state causes no tree notifications. */
void put (juce::ValueTree& t, const char* name, const juce::var& value)
{
    if (! t.hasProperty (name) || t.getProperty (name) != value) t.setProperty (name, value, nullptr);
}
} // namespace

void ShellLayout::load (const juce::ValueTree& ui)
{
    const auto t = ui.getChildWithName (shellId);
    editorSizeRemembered = t.hasProperty ("editorWidth") && t.hasProperty ("editorHeight");
    if (! t.isValid()) return;
    trackListVisible = t.getProperty ("trackListVisible", trackListVisible);
    inspectorVisible = t.getProperty ("inspectorVisible", inspectorVisible);
    trackListWidth = juce::jlimit (minTrackListWidth, maxTrackListWidth, int (t.getProperty ("trackListWidth", trackListWidth)));
    inspectorWidth = juce::jlimit (minInspectorWidth, maxInspectorWidth, int (t.getProperty ("inspectorWidth", inspectorWidth)));
    positionAsTime = t.getProperty ("positionAsTime", positionAsTime);
    editorWidth = juce::jmax (minEditorWidth, int (t.getProperty ("editorWidth", editorWidth)));
    // a host's editor may be shorter than the full layout (EditorSize::compactMinHeight); the standalone clamps it
    editorHeight = juce::jmax (EditorSize::compactMinHeight, int (t.getProperty ("editorHeight", editorHeight)));
}

void ShellLayout::save (juce::ValueTree& ui) const
{
    auto t = shellTree (ui);
    put (t, "trackListVisible", trackListVisible);
    put (t, "inspectorVisible", inspectorVisible);
    put (t, "trackListWidth", trackListWidth);
    put (t, "inspectorWidth", inspectorWidth);
    put (t, "positionAsTime", positionAsTime);
    put (t, "editorWidth", editorWidth);
    put (t, "editorHeight", editorHeight);
}

void loadViewOptions (EditorViewState& view, const juce::ValueTree& ui)
{
    const auto t = ui.getChildWithName (shellId);
    if (! t.isValid()) return;
    view.tool = Tool (juce::jlimit (0, int (Tool::Zoom), int (t.getProperty ("tool", int (view.tool)))));
    view.showPitchCurves = t.getProperty ("showPitchCurves", view.showPitchCurves);
    view.showReferenceTracks = t.getProperty ("showReferenceTracks", view.showReferenceTracks);
    view.showChordLane = t.getProperty ("showChordLane", view.showChordLane);
    view.showTempoLane = t.getProperty ("showTempoLane", view.showTempoLane);
    view.followPlayhead = t.getProperty ("followPlayhead", view.followPlayhead);
    view.auditionOnEdit = t.getProperty ("auditionOnEdit", view.auditionOnEdit);
}

void saveViewOptions (const EditorViewState& view, juce::ValueTree& ui)
{
    auto t = shellTree (ui);
    put (t, "tool", int (view.tool));
    put (t, "showPitchCurves", view.showPitchCurves);
    put (t, "showReferenceTracks", view.showReferenceTracks);
    put (t, "showChordLane", view.showChordLane);
    put (t, "showTempoLane", view.showTempoLane);
    put (t, "followPlayhead", view.followPlayhead);
    put (t, "auditionOnEdit", view.auditionOnEdit);
}
} // namespace vm::ui
