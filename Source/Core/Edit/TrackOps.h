// Track-level operations on the Document.
#pragma once
#include "Core/Edit/EditResult.h"

namespace vm::edit
{
inline constexpr float kMinTrackGainDb = -96.0f, kMaxTrackGainDb = 24.0f;

/** Position of a track in Document::tracks, -1 if unknown. */
int trackIndex (const Document&, TrackId);

/** Adds an empty track (no audio; the engine attaches audio and analysis) at index (-1 or out of range = at
    the end) and returns its id. An empty name becomes "Track N". */
TrackId addTrack (Document&, std::string name = {}, int index = -1);
/** Removes a track. dirty covers the track's former extent. */
EditResult removeTrack (Document&, TrackId);
/** Reorders: moves the track to newIndex (clamped). */
EditResult moveTrack (Document&, TrackId, int newIndex);
EditResult renameTrack (Document&, TrackId, std::string name);
EditResult setTrackColour (Document&, TrackId, std::uint32_t argb);

/** Mixer settings. They do not make note audio stale (no dirty range): the engine applies them live. */
EditResult setTrackGain (Document&, TrackId, float gainDb);
EditResult setTrackPan (Document&, TrackId, float pan); // -1 .. 1
EditResult setTrackMute (Document&, TrackId, bool mute);
/** exclusive = true also clears solo on every other track (plain click vs. modifier-click). */
EditResult setTrackSolo (Document&, TrackId, bool solo, bool exclusive = false);
EditResult setTrackShownAsReference (Document&, TrackId, bool shown);

/** True if the track should be heard: not muted and, if any track is soloed, soloed itself. */
bool isTrackAudible (const Document&, TrackId);

/** Moves the whole track in time: sets Track::offset and shifts every note by the difference, so unedited
    notes stay unedited. */
EditResult setTrackOffset (Document&, TrackId, double offsetSeconds);
} // namespace vm::edit
