// Time grid: bars / beats / ticks against the TempoMap, grid subdivisions, snapping, and editing of the
// tempo map. Plain C++20, no JUCE.
//
// Conventions of the model: a "beat" of the TempoMap is always a quarter note counted from project start;
// tempo events are in those beats; a time signature takes effect at a zero-based bar index. In a bar of
// n/d the bar is n * 4/d quarter notes long and its displayed beats are 1/d notes.
#pragma once
#include "Core/Edit/EditResult.h"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vm::edit
{
// ---- bars, beats, ticks --------------------------------------------------------------------------

/** Display resolution: ticks per quarter note. An eighth-note beat therefore has 480 ticks. */
inline constexpr int kTicksPerQuarter = 960;

/** A musical position. All three parts are zero-based here; formatting adds 1 to bar and beat. */
struct BarBeat
{
    int bar = 0;       // may be negative before project start
    int beat = 0;      // beat inside the bar, in units of the signature's denominator
    double tick = 0.0; // ticks (kTicksPerQuarter per quarter note) past that beat, >= 0
};

/** The signature in force at a bar (the first signature also applies to negative bars). */
TimeSignatureEvent signatureAtBar (const TempoMap&, int bar);
/** Length of one bar of a signature in quarter notes: 4/4 -> 4, 6/8 -> 3, 7/8 -> 3.5. */
double barLengthInBeats (const TimeSignatureEvent&);
/** Quarter-note position of the start of a bar. */
double beatAtBar (const TempoMap&, int bar);
/** The bar containing a quarter-note position. */
int barAtBeat (const TempoMap&, double beat);

BarBeat barBeatAtBeat (const TempoMap&, double beat);
BarBeat barBeatAtSeconds (const TempoMap&, double seconds);
double beatOf (const TempoMap&, const BarBeat&);
double secondsOf (const TempoMap&, const BarBeat&);

/** "12.3.240": bar and beat one-based, ticks zero-based with three digits. withTicks = false gives "12.3". */
std::string formatBarBeat (const BarBeat&, bool withTicks = true);
/** Position read-out for a time: rounds to the nearest tick first so that 3.999999 beats shows as the next beat. */
std::string formatBarBeat (const TempoMap&, double seconds, bool withTicks = true);
/** Parses "12", "12.3" or "12.3.240" (one-based bar and beat). */
std::optional<BarBeat> parseBarBeat (std::string_view text);
/** "1:02.345" (minutes:seconds.milliseconds), "-0:01.500" for negative times. */
std::string formatSeconds (double seconds);

// ---- grid ----------------------------------------------------------------------------------------

enum class GridFeel { Straight, Triplet, Dotted };

/** A grid subdivision: note value 1/division (1, 2, 4, 8, 16, 32, 64), optionally triplet (2/3 of the value)
    or dotted (3/2). division 0 means whole bars. Grid lines restart at every bar line. */
struct Grid
{
    int division = 16;
    GridFeel feel = GridFeel::Straight;

    /** Spacing in quarter notes; 0 for the bar grid. */
    double lengthInBeats() const;
    bool operator== (const Grid&) const = default;
};

/** "1/16", "1/8T", "1/4.", "Bar". */
std::string gridName (const Grid&);
/** The choices for a grid menu: Bar, then 1/1 .. 1/64 straight, triplet and dotted. */
std::vector<Grid> gridChoices();

/** Nearest grid line to a quarter-note position / to a time. Bar lines are always grid lines. */
double snapBeatToGrid (const TempoMap&, double beat, const Grid&);
double snapTimeToGrid (const TempoMap&, double seconds, const Grid&);
/** The first grid line strictly after (direction > 0) or strictly before (direction < 0) a time. */
double nextGridTime (const TempoMap&, double seconds, const Grid&, int direction);

struct GridLine
{
    double seconds = 0.0;
    double beat = 0.0; // quarter notes
    int bar = 0;
    bool isBar = false;  // on a bar line
    bool isBeat = false; // on a beat of the signature (bar lines included)
};
/** Grid lines in [startSeconds, endSeconds], ascending, for drawing rulers and backgrounds. Stops after maxLines. */
std::vector<GridLine> gridLines (const TempoMap&, const Grid&, double startSeconds, double endSeconds, std::size_t maxLines = 20000);

// ---- tempo map editing ---------------------------------------------------------------------------

/** What happens to the notes (and chords) when the tempo map changes. */
enum class NoteTiming
{
    KeepSeconds,        // the audio stays where it is, the grid moves under it. Notes are untouched; chords,
                        // which belong to the audio, are re-positioned so they stay at the same seconds.
    KeepMusicalPosition // notes keep their bar / beat position: starts, ends and time handles are re-timed
                        // (notes are stretched where the tempo changed). Chords keep their beats.
};

inline constexpr double kMinBpm = 10.0;
inline constexpr double kMaxBpm = 999.0;

/** Index of the tempo event in force at a quarter-note position. */
int tempoIndexAtBeat (const TempoMap&, double beat);

/** Replaces the whole tempo list by one tempo. */
EditResult setConstantTempo (Document&, double bpm, NoteTiming);
/** Adds a tempo change at a quarter-note position (replaces the event already there, if any).
    result.index is the index of the event. */
EditResult insertTempoChange (Document&, double beat, double bpm, NoteTiming);
/** Changes the bpm of the tempo event with this index. */
EditResult setTempoChangeBpm (Document&, int index, double bpm, NoteTiming);
/** Moves a tempo change (index >= 1; the first stays at beat 0). The position is clamped between its neighbours. */
EditResult moveTempoChange (Document&, int index, double newBeat, NoteTiming);
/** Removes a tempo change (index >= 1). */
EditResult removeTempoChange (Document&, int index, NoteTiming);
/** Replaces the tempo map (e.g. with a detected one). The map is sanitised: sorted, first events at 0, bpm clamped. */
EditResult replaceTempoMap (Document&, TempoMap, NoteTiming);

/** Sets the signature from a bar on (inserts an event or replaces the one at that bar). numerator 1..64,
    denominator a power of two 1..64, bar >= 0. Signatures do not move anything in time; later signature
    events keep their bar index. */
EditResult setTimeSignature (Document&, int bar, int numerator, int denominator);
/** Removes the signature change at a bar (not bar 0). */
EditResult removeTimeSignature (Document&, int bar);
} // namespace vm::edit
