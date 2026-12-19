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

namespace vm
{
/**
    A host may fade its audio out into its bypass: Logic fades the plugin's input out and then feeds a block of
    digital silence when its bypass is switched on in the middle of playback. Where a later pass of the same audio
    that the bypass ended was recorded over earlier material, that fade (and the silence after it) is no new audio:
    the earlier material is the host's audio there (R3-03). Only the caller knows that the bypass ended the pass;
    a fade or a silence at the end of any other pass is the user's (a region's fade or trim) and is kept.

    `pass` is recorded where `earlier` holds the frame `pass frame + offset` (frames of both at the same rate;
    channel c of the pass is compared with channel min(c, channels - 1) of the earlier audio). `material` are the
    source ranges of `earlier` (seconds) that hold recorded audio. Returns the number of frames of the pass to
    keep: its end moved inwards (by at most maxSeconds) past at most 100 ms of digital silence and then windows of
    ~1 ms where the earlier material exists and the pass is a faded copy of it, up to the first window from the end
    where both are the same audio. Other audio, no earlier material, a longer silence or no same audio within
    maxSeconds keep the whole pass. The start of a pass is never trimmed.
*/
std::int64_t trimHostFadeOut (const AudioData& pass, const AudioData& earlier, std::int64_t offset, const std::vector<SourceRange>& material,
                              double maxSeconds = 0.25);
} // namespace vm
