// VibeMelo data model. Plain value types, no JUCE, no threads.
// This header is the contract between analysis, DSP, edit operations, engine and UI.
// Changes here must be additive (new fields with defaults, new functions); never change meaning of existing fields.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vm
{
using NoteId = std::uint64_t;
using TrackId = std::uint64_t;

// ---- audio -------------------------------------------------------------------------------------

/** Source audio of one track. Immutable once shared. */
struct AudioData
{
    double sampleRate = 44100.0;
    std::vector<std::vector<float>> channels; // all the same length

    std::size_t numChannels() const { return channels.size(); }
    std::size_t numFrames() const { return channels.empty() ? 0 : channels.front().size(); }
    double duration() const { return sampleRate > 0 ? double (numFrames()) / sampleRate : 0.0; }
};

/** Frame-wise analysis of a track's source audio. Frame i is centred at time i * hopSeconds (source time). */
struct PitchTrack
{
    double hopSeconds = 0.0;
    std::vector<float> midi;      // fractional MIDI note number (69 = A4 = 440 Hz); 0 where no pitch was found
    std::vector<float> voiced;    // 0..1, confidence that the frame is pitched
    std::vector<float> rms;       // linear RMS level of the frame
    std::vector<float> sibilance; // 0..1, how much the frame is unpitched high-frequency noise (s, sh, t, breath)

    std::size_t numFrames() const { return midi.size(); }
};

// ---- notes -------------------------------------------------------------------------------------

enum class NoteKind
{
    Pitched,  // has a pitch; all tools apply
    Sibilant, // unpitched consonant / breath; pitch and formant edits do not apply, level and timing do
    Noise     // other unpitched material (percussive, residual)
};

/** A warp point inside a note: source time srcTime plays at timeline time dstTime (both absolute seconds). */
struct TimeHandle
{
    double srcTime = 0.0;
    double dstTime = 0.0;
};

/**
    One note ("blob"). A note is a slice [srcStart, srcEnd) of the track's source audio that plays at
    [start, end) on the timeline. Everything the user edits is stored as a parameter here; the source audio
    and its analysis are never modified. A freshly analysed note has start == srcStart, end == srcEnd and
    all edit parameters at their defaults, which must render (near) identically to the source.

    Times are seconds. Source times are relative to the start of the track's audio; timeline times are
    absolute project time (a track's audio starts at Track::offset on the timeline, so an unedited note
    has start == srcStart + track.offset).
*/
struct Note
{
    NoteId id = 0;
    NoteKind kind = NoteKind::Pitched;

    // slice of source audio
    double srcStart = 0.0;
    double srcEnd = 0.0;

    // detected properties of that slice (set by analysis, recomputed on split / merge)
    float detectedPitch = 0.0f; // pitch centre, fractional MIDI note number. 0 for unpitched notes
    float detectedRms = 0.0f;   // linear RMS of the slice
    float detectedPeak = 0.0f;  // linear peak of the slice

    // ---- edits ----
    double start = 0.0; // timeline position
    double end = 0.0;
    std::vector<TimeHandle> timeHandles; // optional interior warp points, sorted, strictly inside the note

    float pitchShift = 0.0f;      // semitones added to the pitch centre
    float pitchModulation = 1.0f; // scale of fast pitch movement (vibrato, scoops). 1 = as sung, 0 = flat, <0 inverted
    float pitchDrift = 1.0f;      // scale of slow pitch movement across the note. 1 = as sung, 0 = none
    float formantShift = 0.0f;    // semitones; moves the spectral envelope independently of pitch
    float gainDb = 0.0f;
    float fadeIn = 0.0f;  // seconds, from note start
    float fadeOut = 0.0f; // seconds, to note end
    float attackSpeed = 0.0f; // -1 (slower, softer attack) .. +1 (faster, harder attack); 0 = unchanged
    bool muted = false;

    /** True once the user has set this note's pitch centre directly (drag, typed value, keyboard step).
        Automatic pitch correction leaves such notes alone unless asked to include them, and never sets the
        flag itself. Cleared when the pitch centre is reset. Not an edit parameter: isEdited() ignores it. */
    bool pitchEditedByHand = false;

    double srcDuration() const { return srcEnd - srcStart; }
    double duration() const { return end - start; }

    /** Displayed / snapped pitch centre after edits. */
    float pitch() const { return detectedPitch + pitchShift; }

    /** True if any edit parameter differs from "as analysed" (track offset must be passed for the time check). */
    bool isEdited (double trackOffset = 0.0) const;
};

/** Timeline -> source time inside a note (piecewise linear through start/handles/end). Clamps outside. */
double noteSrcTimeAt (const Note&, double timelineTime);
/** Source -> timeline time inside a note. Clamps outside. */
double noteTimelineTimeAt (const Note&, double srcTime);

// ---- pitch math shared by renderer and UI ------------------------------------------------------

/**
    The pitch of a note over its source slice, split into the three parts the tools control:
      original(t) = detectedPitch + drift(t) + modulation(t)
      edited(t)   = detectedPitch + pitchShift + pitchDrift * drift(t) + pitchModulation * modulation(t)
    Sampled on the PitchTrack frame grid. Unvoiced frames inside the note are filled by interpolation,
    so every sample is a valid pitch (valid[] tells which ones were really voiced).
*/
struct NotePitchCurve
{
    double firstFrameTime = 0.0; // source time of sample 0
    double hopSeconds = 0.0;
    std::vector<float> original;   // fractional MIDI
    std::vector<float> drift;      // semitones, slow component
    std::vector<float> modulation; // semitones, fast component
    std::vector<bool> valid;

    bool empty() const { return original.empty(); }
    std::size_t size() const { return original.size(); }
    double srcTimeOf (std::size_t i) const { return firstFrameTime + double (i) * hopSeconds; }
};

NotePitchCurve computeNotePitchCurve (const PitchTrack&, const Note&);

/** Edited pitch (fractional MIDI) of sample i of the curve, with the note's pitch edits applied. */
float editedPitch (const Note&, const NotePitchCurve&, std::size_t i);
/** Same, linearly interpolated at an arbitrary source time (clamped to the curve). Returns note.pitch() if the curve is empty. */
float editedPitchAtSrcTime (const Note&, const NotePitchCurve&, double srcTime);
/** Original pitch at a source time (clamped). Returns note.detectedPitch if the curve is empty. */
float originalPitchAtSrcTime (const Note&, const NotePitchCurve&, double srcTime);

// ---- musical context ---------------------------------------------------------------------------

/** Piecewise-constant tempo and a single time signature per bar range. Beats are quarter notes from project start. */
struct TempoEvent
{
    double beat = 0.0;
    double bpm = 120.0;
};
struct TimeSignatureEvent
{
    int bar = 0; // zero-based bar index where it takes effect
    int numerator = 4;
    int denominator = 4;
};
struct TempoMap
{
    std::vector<TempoEvent> tempos { TempoEvent {} };                 // sorted by beat, first at beat 0
    std::vector<TimeSignatureEvent> signatures { TimeSignatureEvent {} }; // sorted by bar, first at bar 0

    double secondsAtBeat (double beat) const;
    double beatAtSeconds (double seconds) const;
    double bpmAtBeat (double beat) const;
};

/** Key and scale. degreeCents lists the scale degrees as cents above the tonic (first is 0). */
struct Scale
{
    int tonic = 0;              // pitch class 0..11, 0 = C
    std::string name = "Major"; // "Major", "Minor", "Chromatic", "Dorian", ...
    std::vector<float> degreeCents { 0, 200, 400, 500, 700, 900, 1100 };
};

/** Tuning system: reference pitch and per pitch-class deviation from 12-tone equal temperament. */
struct Tuning
{
    double referenceHz = 440.0; // frequency of A4
    std::string name = "Equal Temperament";
    std::array<float, 12> centsOffset {}; // index = pitch class (0 = C)
};

/** A chord symbol on the chord track. */
struct ChordEvent
{
    double startBeat = 0.0;
    double endBeat = 0.0;
    int root = 0;        // pitch class 0..11
    std::string quality; // "" (major), "m", "7", "m7", "maj7", "dim", "m7b5", "aug", "sus2", "sus4", "6", "5", ...
    int bass = -1;       // pitch class of a slash bass, -1 = root
};

// ---- tracks and document -----------------------------------------------------------------------

enum class Algorithm
{
    Melodic,    // single voice: pitch detection + note blobs (the main mode)
    Percussive, // unpitched: notes are hits, only timing / level edits
    Universal   // no note detection; whole file as stretchable material
};

/** A stretch of a track's source audio, in source seconds. */
struct SourceRange
{
    double start = 0.0;
    double end = 0.0;
};

struct Track
{
    TrackId id = 0;
    std::string name;
    std::uint32_t colour = 0xffe8a33d; // ARGB
    Algorithm algorithm = Algorithm::Melodic;

    std::shared_ptr<const AudioData> audio;  // may be null (empty track)
    std::shared_ptr<const PitchTrack> pitch; // null until analysed
    double offset = 0.0;                     // timeline position of the audio start, seconds

    std::vector<Note> notes; // sorted by start; notes of one track never overlap on the timeline

    /** Source audio the user deleted (notes removed or cut away). It stays silent at its original place instead of
        playing through as uncovered audio. Sorted, merged. Notes that still reference this audio play normally. */
    std::vector<SourceRange> removedSource;
    void addRemovedSource (double srcStart, double srcEnd);

    float gainDb = 0.0f;
    float pan = 0.0f; // -1..1
    bool mute = false;
    bool solo = false;
    bool showAsReference = false; // draw this track's notes greyed in the editor while another track is edited

    Note* findNote (NoteId);
    const Note* findNote (NoteId) const;
    double endTime() const; // timeline end of audio / last note
};

struct Document
{
    std::vector<Track> tracks;
    TempoMap tempo;
    Scale scale;
    Tuning tuning;
    std::vector<ChordEvent> chords; // sorted, non-overlapping
    std::uint64_t nextId = 1;       // source of NoteId / TrackId; never reused

    std::uint64_t newId() { return nextId++; }
    Track* findTrack (TrackId);
    const Track* findTrack (TrackId) const;
    double endTime() const;
};

// ---- helpers -----------------------------------------------------------------------------------

inline double midiToHz (double midi, double referenceHz = 440.0) { return referenceHz * std::pow (2.0, (midi - 69.0) / 12.0); }
inline double hzToMidi (double hz, double referenceHz = 440.0) { return 69.0 + 12.0 * std::log2 (hz / referenceHz); }
inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }
inline double gainToDb (double gain) { return gain > 1.0e-9 ? 20.0 * std::log10 (gain) : -180.0; }

} // namespace vm
