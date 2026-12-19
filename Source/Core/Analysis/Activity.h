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
/** The frames [from, to) of a pass to merge over earlier material (see trimHostFades). */
struct PassExtent
{
    std::int64_t from = 0, to = 0;
};

/**
    A host may fade its audio into the plugin at the edges of a pass: Logic fades the input out and then feeds a
    block of digital silence when its bypass is switched on in the middle of playback, and fades in when playback
    starts. Where a later pass of the same audio is recorded over earlier material, such a fade (and the silence
    beyond it) is no new audio: the earlier material is the host's audio there (R3-03).

    `pass` is recorded where `earlier` holds the frame `pass frame + offset` (frames of both at the same rate;
    channel c of the pass is compared with channel min(c, channels - 1) of the earlier audio). `material` are the
    source ranges of `earlier` (seconds) that hold recorded audio. Returns the frames of the pass to keep: its
    ends are moved inwards (by at most maxSeconds each) past windows of ~1 ms where the earlier material exists and
    the pass is a faded copy of it or silence, up to the first window from that end where both are the same audio.
    Other audio, or no earlier material, leaves the pass whole.
*/
PassExtent trimHostFades (const AudioData& pass, const AudioData& earlier, std::int64_t offset, const std::vector<SourceRange>& material,
                          double maxSeconds = 0.25);
} // namespace vm
