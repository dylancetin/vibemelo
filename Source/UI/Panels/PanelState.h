// Small pieces of UI state this area keeps in Session::uiState(), so that they survive closing the editor
// and are shared between the inspector, the tempo dialog and the tempo lane.
#pragma once
#include "UI/AppContext.h"

namespace vm::ui::panels
{
/** What tempo edits do to the notes (see edit::NoteTiming). Default: notes keep their absolute time. */
inline edit::NoteTiming noteTimingPreference (Session& s)
{
    return bool (s.uiState().getProperty ("tempoKeepsMusicalPosition", false)) ? edit::NoteTiming::KeepMusicalPosition
                                                                                : edit::NoteTiming::KeepSeconds;
}
inline void setNoteTimingPreference (Session& s, edit::NoteTiming t)
{
    s.uiState().setProperty ("tempoKeepsMusicalPosition", t == edit::NoteTiming::KeepMusicalPosition, nullptr);
}

inline bool flag (Session& s, const juce::Identifier& name, bool fallback) { return bool (s.uiState().getProperty (name, fallback)); }
inline void setFlag (Session& s, const juce::Identifier& name, bool value) { s.uiState().setProperty (name, value, nullptr); }

/** "4/4", "6/8". */
inline juce::String signatureText (const TimeSignatureEvent& e) { return juce::String (e.numerator) + "/" + juce::String (e.denominator); }
/** "44.1 kHz", "48 kHz". */
inline juce::String sampleRateText (double hz)
{
    const double k = hz / 1000.0;
    return juce::String (k, std::abs (k - std::round (k)) < 0.005 ? 0 : 1) + " kHz";
}
} // namespace vm::ui::panels
