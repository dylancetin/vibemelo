// Small value types shared by the engine classes (session, render cache, playback, project files).
// JUCE (core only), no GUI.
#pragma once
#include "Core/Model/Types.h"
#include <juce_core/juce_core.h>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

namespace vm
{
/** A span of time in seconds, [start, end). */
struct TimeRange
{
    double start = 0.0;
    double end = 0.0;
    bool isEmpty() const { return end <= start; }
    bool operator== (const TimeRange& o) const { return start == o.start && end == o.end; }
};

/** A timeline range of one track. */
struct TrackRange
{
    TrackId track = 0;
    double start = 0.0;
    double end = 0.0;
};

/**
    What an edit reports back to the session: the timeline ranges, per track, whose rendered audio is no
    longer valid.

    The session additionally compares the notes before and after the edit itself and re-renders whatever
    differs (old and new position of each changed note plus a margin, widened to the runs of joined notes
    they overlap, see diffForRender), and it re-renders a whole track when its audio, analysis or offset
    changed. So for ordinary note edits returning `{}` is correct; report ranges only for effects that the
    comparison cannot see, or as an explicit statement of intent.
*/
struct RenderRanges
{
    std::vector<TrackRange> ranges;

    RenderRanges& add (TrackId track, double start, double end)
    {
        if (end > start) ranges.push_back ({ track, start, end });
        return *this;
    }
    /** Marks the whole track. */
    RenderRanges& addTrack (TrackId track)
    {
        ranges.push_back ({ track, 0.0, std::numeric_limits<double>::max() });
        return *this;
    }
    /** Nothing beyond what the session detects on its own. */
    static RenderRanges automatic() { return {}; }
};

/** Engine-side data of a track that is not part of vm::Track (Types.h is a shared contract). Undoable with the document. */
struct TrackExtra
{
    /** Where the audio came from (full path of an imported file); empty for transferred material. */
    juce::String sourceFile;
    /** Source-time ranges (seconds from the start of Track::audio) that hold real material. Empty = all of it.
        Only tracks filled by the plugin's transfer have several ranges: the gaps between recorded passes are
        silence in the track's audio, and the plugin passes its input through there. */
    std::vector<TimeRange> material;

    bool operator== (const TrackExtra& o) const { return sourceFile == o.sourceFile && material == o.material; }
};

/** Everything that is undoable and saved: the document plus the engine's per-track extras. */
struct ProjectState
{
    Document doc;
    std::map<TrackId, TrackExtra> extras;
    /** Level of the whole mix in dB (the header's master level). Saved in ProjectSettings, kept here so that
        changing it is an undo step like any other edit. */
    float masterGainDb = 0.0f;

    /** Timeline ranges of a track where material exists (see TrackExtra::material). Empty if the track has no audio. */
    std::vector<TimeRange> materialOnTimeline (const Track&) const;
};

/** What the plugin knows about its host's transport for one audio block. */
struct HostTransport
{
    bool playing = false;
    double timeSeconds = 0.0;   // timeline position of the first sample of the block
    bool hasTimeSamples = false;
    std::int64_t timeSamples = 0; // same in samples, if the host provides it (preferred)
    double bpm = 0.0;           // 0 = unknown
    int sigNumerator = 0;       // 0 = unknown
    int sigDenominator = 0;
};

struct StereoGain
{
    float left = 1.0f;
    float right = 1.0f;
};

bool anyTrackSoloed (const Document&);
/** Linear gains of a track in the mix: gain, pan (balance law, unity at centre), mute and solo applied. */
StereoGain trackMixGain (const Track&, bool anySolo);

/** Field-wise comparison of all note fields known to the engine. */
bool notesEqual (const Note&, const Note&);
bool notesEqual (const std::vector<Note>&, const std::vector<Note>&);

/** Timeline ranges that must be re-rendered to get from one document to another (see RenderRanges), plus the
    ranges an edit reported. Every range is widened to the runs of notes it overlaps before and after (see
    vm::noteRuns): the renderer synthesises a run as one, so an edit anywhere in it changes all of it (R2-06). */
RenderRanges diffForRender (const Document& before, const Document& after, const std::vector<TrackRange>& reported = {});

/** True when no MessageManager exists (tests, command line tool) or the caller is on the message thread. */
bool isMessageThreadOrNone();
} // namespace vm
