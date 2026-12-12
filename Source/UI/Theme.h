// VibeMelo visual identity: one dark theme. Every colour and metric used by the UI comes from here, so the look
// stays consistent across panels built by different people. Add entries here rather than hard-coding values.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace vm::ui::theme
{
using juce::Colour;

// surfaces, darkest to lightest
inline const Colour window        { 0xff101216 }; // behind everything
inline const Colour panel         { 0xff171a20 }; // side panels, bars
inline const Colour panelRaised   { 0xff1e222a }; // controls, headers inside panels
inline const Colour control       { 0xff262b35 }; // buttons, fields
inline const Colour controlHover  { 0xff303644 };
inline const Colour controlActive { 0xff3a4152 };
inline const Colour outline       { 0xff2b303b }; // hairlines between areas
inline const Colour popup         { 0xff20242d };

// note editor canvas
inline const Colour canvas        { 0xff13151a }; // rows of notes outside the scale / black keys
inline const Colour canvasInScale { 0xff191c23 }; // rows of scale notes
inline const Colour canvasTonic   { 0xff1e222b }; // rows of the tonic
inline const Colour canvasChord   { 0xff20262e }; // rows of the current chord's tones (when chord snap is on)
inline const Colour gridBar       { 0xff343a47 };
inline const Colour gridBeat      { 0xff262b35 };
inline const Colour gridSub       { 0xff1d2129 };
inline const Colour rowLine       { 0xff1c1f26 };

// text
inline const Colour text          { 0xffe7e9ef };
inline const Colour textDim       { 0xff9198a8 };
inline const Colour textFaint     { 0xff5d6475 };

// accents
inline const Colour accent        { 0xff35d0ba }; // brand teal: active notes, primary buttons, focus
inline const Colour accentDeep    { 0xff1f8f86 };
inline const Colour select        { 0xffa78bfa }; // selection violet
inline const Colour selectDeep    { 0xff6d4fd6 };
inline const Colour playhead      { 0xffff5c8a };
inline const Colour cycle         { 0x3335d0ba };
inline const Colour warn          { 0xffffb454 };
inline const Colour danger        { 0xffff6b6b };
inline const Colour ok            { 0xff6ee7a0 };
inline const Colour record        { 0xffff4d5e };

// notes
inline const Colour noteFill        { 0xff2aa89a }; // body of an active-track note (draw as a soft vertical gradient to noteFillLight)
inline const Colour noteFillLight   { 0xff5fe3cf };
inline const Colour noteOutline     { 0xff0c5f58 };
inline const Colour noteSelFill     { 0xff8468ee };
inline const Colour noteSelFillLight{ 0xffc4b3ff };
inline const Colour noteSelOutline  { 0xffefeaff };
inline const Colour noteEdited      { 0xff8be9dc }; // marker for notes that carry edits
inline const Colour noteUnpitched   { 0xff5b6b7d }; // sibilant / noise notes (draw hatched)
inline const Colour noteMuted       { 0xff3a404c };
inline const Colour noteReference   { 0x665d6678 }; // other tracks shown for reference
inline const Colour pitchCurve      { 0xffd8fff8 }; // edited pitch curve over notes
inline const Colour pitchCurveOrig  { 0x669198a8 }; // original curve where it differs
inline const Colour separation      { 0xffe7e9ef };

/** Per-track colours offered for new tracks (Track::colour). */
inline const std::array<Colour, 8> trackColours { Colour { 0xff35d0ba }, Colour { 0xff60a5fa }, Colour { 0xffa78bfa }, Colour { 0xfff472b6 },
                                                  Colour { 0xfffbbf24 }, Colour { 0xff86efac }, Colour { 0xfffb923c }, Colour { 0xff94a3b8 } };

// metrics (logical pixels)
inline constexpr int topBarHeight = 44;
inline constexpr int toolBarHeight = 38;
inline constexpr int rulerHeight = 24;
inline constexpr int laneHeight = 22;     // key lane, chord lane
inline constexpr int pitchRulerWidth = 64;
inline constexpr int sidePanelWidth = 260;
inline constexpr int trackRowHeight = 44;
inline constexpr int controlHeight = 24;
inline constexpr int gap = 8;
inline constexpr float corner = 5.0f;

inline juce::Font font (float size = 13.0f, bool bold = false)
{
    return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
}
inline juce::Font monoFont (float size = 13.0f)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), size, juce::Font::plain));
}
} // namespace vm::ui::theme
