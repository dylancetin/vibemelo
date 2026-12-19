// Resynthesis entry points (contract). Implementations live in Source/Core/DSP.
#pragma once
#include "Core/Model/Types.h"
#include <functional>

namespace vm
{
/** Opaque per-track data the renderer precomputes once from the source audio and its analysis
    (pitch marks, envelopes, ...). Immutable and safe to share between threads. */
struct PreparedSource;

/** Blocking; call on a worker thread when a track is analysed. */
std::shared_ptr<const PreparedSource> prepareSource (std::shared_ptr<const AudioData>, std::shared_ptr<const PitchTrack>);

struct RenderRequest
{
    const PreparedSource* source = nullptr;
    const std::vector<Note>* notes = nullptr; // the track's notes (sorted by start, non-overlapping)
    const std::vector<SourceRange>* removedSource = nullptr; // Track::removedSource (may be null)
    /** Source ranges (seconds) that hold recorded audio; the rest of the source is padding silence, e.g. the
        gaps between transfer passes. Null or empty: all of the source. */
    const std::vector<SourceRange>* material = nullptr;
    double trackOffset = 0.0;                 // Track::offset
    double startTime = 0.0;                   // timeline range to render, seconds
    double endTime = 0.0;
    double sampleRate = 44100.0;              // output sample rate (may differ from the source's)
};

/**
    Renders the timeline range of one track with all note edits applied, pre track gain / pan / mute.
    out gets one vector per source channel, each round ((endTime - startTime) * sampleRate) samples.

    Requirements:
      - Deterministic and chunk-independent: rendering [a,b) and [b,c) separately and concatenating gives
        the same samples as rendering [a,c) at once. The engine re-renders only the ranges an edit touched.
      - Unedited notes reproduce the source (near bit-exact), so loading a file changes nothing audibly.
      - Timeline ranges not covered by any note play the source audio at its original position, unless that
        source audio belongs to a note that has been moved / stretched / deleted elsewhere.
      - shouldCancel is polled regularly; when it returns true the function returns false and out is undefined.
    Thread-safe, blocking.

    Notes on the implementation (Renderer.cpp):
      - Output samples sit on the grid k / sampleRate of the timeline; startTime is rounded to it.
      - "Moved / stretched" is read from the notes: a note whose time map is not the identity silences its
        source slice wherever no note covers it. Deleted audio is passed in removedSource and is silent
        in place the same way.
      - A note's crossfade with a neighbour that plays other audio is centred on its edge, except where the
        note's source has no audio beyond that edge (the start or end of the source or of a material range):
        there it lies wholly inside the note, so that the note fades in (out) from silence instead of
        starting at half its level with a step. The neighbour then fades inside itself as well where what it
        would play across the edge is audio taken elsewhere or no audio.
      - Inside a stretched note the audio follows noteSrcTimeAt at the note's ends and at its time handles;
        between them transients are kept at original speed and the rest takes up the difference.
*/
bool renderTrack (const RenderRequest&, std::vector<std::vector<float>>& out, const std::function<bool()>& shouldCancel = {});

/**
    Timeline extents [start, end) of the runs of notes that join each other on the timeline (one starts where
    the previous ends, or earlier), sorted by start; a note that joins no other is a run of its own.

    renderTrack resynthesises notes that join on the timeline and in the source as one chain, and lays the
    synthesis marks of a chain from its start: an edit to one note of a chain, or to the audio right next to
    one of its ends, changes the audio of the whole chain (R2-06). A run is the chain or a little more (notes
    that join only on the timeline). Whoever renders only the ranges an edit touched must widen every range
    to the runs it overlaps, in the notes before the edit and in the notes after it.
*/
std::vector<SourceRange> noteRuns (const std::vector<Note>& notes);
} // namespace vm
