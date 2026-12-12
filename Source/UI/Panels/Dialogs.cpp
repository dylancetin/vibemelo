// Entry points that are not tied to one dialog. The dialogs themselves live in MacroDialogs.cpp,
// ScaleEditor.cpp, TempoDialog.cpp and ExportDialog.cpp; the floating panel they share is DialogPanel.
#include "Dialogs.h"
#include "DialogPanel.h"

namespace vm::ui
{
void closeAllDialogs() { panels::closeDialogs(); }
} // namespace vm::ui
namespace vm::ui
{ // TEMP STUBS
void showScaleEditor (AppContext&, juce::Component*) {}
void showTempoDialog (AppContext&, juce::Component*) {}
void showExportDialog (AppContext&, juce::Component*) {}
}
