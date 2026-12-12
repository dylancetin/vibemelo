// VibeMelo's own icon set: every icon is a juce::Path drawn on a 24 x 24 grid, part stroked, part filled.
#pragma once
#include "UI/AppContext.h"

namespace vm::ui
{
enum class Icon
{
    None,
    // transport
    Play, Stop, ToStart, Cycle, Record,
    // top bar
    Undo, Redo, PanelLeft, PanelRight, Import, Export, Speaker, Menu,
    // tools
    ToolMain, ToolPitch, ToolPitchModulation, ToolPitchDrift, ToolFormant, ToolAmplitude, ToolFade, ToolTiming,
    ToolTimeHandle, ToolAttackSpeed, ToolSeparation, ToolScroll, ToolZoom,
    // macros
    MacroPitch, MacroTime, MacroLevel,
    // view toggles
    PitchCurves, Reference, ChordLane, TempoLane, Follow, Audition,
    // misc
    Plus, ChevronDown, Magnet, Grid, Note, Drop
};

struct IconShape
{
    juce::Path stroke; // drawn with a round 1.6 unit stroke
    juce::Path fill;
};

const IconShape& iconShape (Icon);
Icon iconForTool (Tool);

/** Draws the icon centred in area, scaled to fit the smaller side. */
void drawIcon (juce::Graphics&, Icon, juce::Rectangle<float> area, juce::Colour colour, float strokeUnits = 1.6f);
} // namespace vm::ui
