// What the shell remembers in session.uiState(): panel visibility and sizes, the position display mode, the
// plugin editor's size, and the toolbar's view options. Stored in a child tree "Shell", so it travels with the
// project and with the plugin state, and survives closing the editor window.
#pragma once
#include "UI/AppContext.h"
#include "UI/Shell/EditorSize.h"

namespace vm::ui
{
struct ShellLayout
{
    static constexpr int minTrackListWidth = 176, maxTrackListWidth = 420;
    static constexpr int minInspectorWidth = 200, maxInspectorWidth = 480;
    static constexpr int minEditorWidth = EditorSize::minWidth, minEditorHeight = EditorSize::minHeight;

    bool trackListVisible = true;
    bool inspectorVisible = true;
    int trackListWidth = 224;
    int inspectorWidth = theme::sidePanelWidth;
    bool positionAsTime = false;
    int editorWidth = EditorSize::preferredWidth, editorHeight = EditorSize::preferredHeight;
    bool editorSizeRemembered = false; // the state holds an editor size (else the editor picks one for the display)

    void load (const juce::ValueTree& uiState);
    void save (juce::ValueTree& uiState) const;
};

/** Tool and display options of the note editor that the toolbar owns. */
void loadViewOptions (EditorViewState&, const juce::ValueTree& uiState);
void saveViewOptions (const EditorViewState&, juce::ValueTree& uiState);
} // namespace vm::ui
