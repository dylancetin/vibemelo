// Where a recording holds sound at all: used to keep a transfer's silent stretches (a host renders a track for a
// while after its last region) from counting as material. Plain C++, no JUCE.
#pragma once
#include "Core/Model/Types.h"
#include <vector>

namespace vm
{
struct ActivityOptions
{
    /** A stretch is audible if a sample of any channel reaches this level (dBFS). */
    double thresholdDb = -80.0;
    /** Silences shorter than this (seconds) between audible stretches do not split them. */
    double minGap = 0.25;
    /** Audible stretches are widened by this much on both sides (seconds), then clipped to the searched range. */
    double pad = 0.05;
    /** Resolution of the search (seconds). */
    double window = 0.005;
};

/** The audible stretches of `audio` between source times `from` and `to` (seconds), sorted, not overlapping.
    Empty if it is silent throughout. */
std::vector<SourceRange> audibleRanges (const AudioData& audio, double from, double to, const ActivityOptions& = {});
} // namespace vm
