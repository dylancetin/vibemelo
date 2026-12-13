// Entry points of the macro dialogs and editors. Each opens a non-modal popup or callout owned by
// itself (no modal loops), anchored to the given component (may be null: centre over the editor).
#pragma once
#include "UI/AppContext.h"

namespace vm::ui
{
void showCorrectPitchDialog (AppContext&, juce::Component* anchor);
void showQuantizeTimeDialog (AppContext&, juce::Component* anchor);
void showLevelingDialog (AppContext&, juce::Component* anchor);
void showSibilantBalanceDialog (AppContext&, juce::Component* anchor);
void showScaleEditor (AppContext&, juce::Component* anchor);   // key, scale, tuning system, reference pitch
void showTempoDialog (AppContext&, juce::Component* anchor);   // tempo and time signature
void showExportDialog (AppContext&, juce::Component* anchor);  // what to export, format, sample rate, bit depth, then a file chooser
/** True while the export dialog of this editor is open (it shows the progress and the outcome itself). */
bool isExportDialogOpen (AppContext&);
/** Closes any open dialog (called when the editor is destroyed). */
void closeAllDialogs();
} // namespace vm::ui
