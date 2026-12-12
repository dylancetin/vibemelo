# Deferred scope: polyphonic editing and the sound editor

VibeMelo v1 covers single-voice material plus the studio features around it (multitrack, chord track, scale and
tempo editing, inspector, macros). Two parts of the reference feature set were left out on purpose because they
are a different class of DSP problem. This document records what they are, where they would attach to the
existing code, and how to build them, so the work can be picked up later without redoing the survey.

Reference material is in `melodyne-screenshots/` (gitignored); screenshot ids below are file names in that folder
without extension. Use them for behaviour, not for look or naming (see "Originality" in `CLAUDE.md`).

## 1. What is missing

### 1.1 Polyphonic note editing

Editing individual notes inside chords of one recording (piano, guitar, a full mix), each with the same tools
as a monophonic note.

| Behaviour | Reference |
| --- | --- |
| Two polyphonic algorithms offered next to the existing three: one for sustained sources (strings, organ, pads), one for decaying sources (piano, guitar, plucked) | `menus-dialogs__JdL3yjzubuQ_t00m42.23s` |
| Blobs stack vertically at the same time position; many small notes per chord | `polyphonic-dna__LFgvMoWpIlI_t03m18.88s`, `chord-track__2PX4ZzROe14_t02m47.37s` |
| A single note inside a chord is selected, moved in pitch, levelled or muted while the rest of the chord is untouched | `polyphonic-dna__f8U04OMOge0_t01m28.33s` (two notes dragged, outline boxes show targets, inspector shows +3.12 dB) |
| Slides between chords are drawn as transition lines between stacked notes | same |
| Chord track and "snap to chord / chord scale" are most useful here: lanes shaded per chord | `chord-track__2PX4ZzROe14_t02m47.37s`, `snap-menu__2PX4ZzROe14_t01m30.50s` |
| Note assignment mode: a correction view where the user fixes detection. Notes sit in grey boxes; context menu offers separate note, separate at start lines, separate as trills, reset separations to grid, merge, convert selection to connected sequence; detected-but-inactive notes can be activated, overtones mistaken for notes can be deactivated | `note-assignment__hJmGgcJVBQs_t07m36.62s`, `daw-ara__hJmGgcJVBQs_t01m58.55s`, `web/WasKannM5-NAmode` |

### 1.2 Sound editor

A per-track timbre editor docked under the note editor, operating on the harmonic structure of the notes
rather than on the mixed signal.

| Panel | Behaviour | Reference |
| --- | --- | --- |
| Harmonics | One bar per harmonic number (1 to 64, more on request). Dragging a bar changes that partial's level for all notes of the track, relative to each note's own fundamental. Group drag with a modifier key. Gear menu: reset, copy, paste, clear, shuffle spectrum, show all harmonics | `sound-editor__JdL3yjzubuQ_t04m43.53s`, `..._t06m57.97s`, `..._t09m40.33s` |
| Lo / Hi | The same, for the lowest and highest partial ranges | tab row in `sound-editor__RkQ2l5TWqeY_t00m51.07s` |
| EQ | Bars on a fixed frequency axis (100 Hz to 12.8 kHz, note names underneath): an equaliser whose bands sit on musical pitches | `main-window__JdL3yjzubuQ_t00m30.27s`, `sound-editor__JdL3yjzubuQ_t01m19.23s` |
| Macro sliders under the bars | Brilliance, contour (exaggerate or flatten the spectral shape, negative values invert it), formant shift of the whole spectrum in cents | tooltips in `inspector__JdL3yjzubuQ_t10m20.33s`, `sound-editor__JdL3yjzubuQ_t01m19.23s`, `..._t02m36.00s` |
| Synth | Three breakpoint envelopes over note time (spectrum, formant, amplitude), each switchable, plus "resynthesize" amounts that blend from the recorded sound toward a resynthesised one | `sound-editor__JdL3yjzubuQ_t04m11.93s`, `..._t07m45.23s`, `..._t08m33.23s` |
| Layout | Panels can be shown side by side; global bypass | `sound-editor__JdL3yjzubuQ_t06m57.97s` |

## 2. Why it is deferred

The v1 resynthesiser works on one voice: it finds pitch periods in the waveform and overlap-adds them. That is
cheap and sounds natural, and it cannot work when several pitches sound at once, because there is no single
period. Polyphonic editing needs the signal decomposed into per-note components first, and the quality of the
whole feature is the quality of that decomposition. Expect a first implementation to be clearly behind the
commercial reference on dense material (full mixes, fast piano with pedal), and acceptable on clean guitar,
piano and stacked vocals.

The sound editor depends on the same decomposition (it needs each note's partials), which is why the two are
listed together. A reduced version for monophonic tracks only is possible without it (section 5.1).

## 3. How it attaches to the current code

Nothing in v1 has to be redesigned; the additions are:

**Model (`Source/Core/Model/Types.h`, additive)**

- `Algorithm`: add `PolyphonicSustain`, `PolyphonicDecay`.
- `Track::notes` may overlap in time for polyphonic tracks. The "notes of one track never overlap" invariant
  becomes "never overlap within one voice / pitch lane"; every edit operation that enforces non-overlap
  (`Source/Core/Edit`) needs a per-algorithm rule. This is the widest-reaching change.
- `Note`: `bool active` (detected but switched off in note assignment mode; its energy stays in the residual
  or in a neighbour), and a reference into the decomposition (partial-track ids or a mask id).
- `PitchTrack` stays as is for monophonic tracks. Polyphonic tracks get a new analysis product, e.g.
  `PartialSet` (section 4.2), stored next to it in `Track`.
- Track-level timbre state for the sound editor: per-harmonic gains, EQ band gains, macro values, three
  envelopes, resynthesis amounts, bypass.

**Analysis (`Source/Core/Analysis`)**: a second pipeline behind `analyzeAudio` selected by algorithm; it returns
overlapping notes and the decomposition.

**DSP (`Source/Core/DSP`)**: `prepareSource` / `renderTrack` keep their contract (chunk-independent, unedited
equals source). A second renderer handles polyphonic tracks; the sound editor is a per-note spectral stage
inside it, and for monophonic tracks a stage in the existing renderer.

**Engine**: nothing structural. Analysis takes much longer (minutes for a song), so progress, cancel and
caching of the decomposition in the project file matter more.

**UI**: note editor must draw and hit-test overlapping notes; note assignment mode is a second interaction mode
of the same view; the sound editor is a new dockable bottom panel.

## 4. Building polyphonic editing

### 4.1 Multi-pitch detection

Goal: for each time frame, the set of sounding fundamentals; then notes with onsets and offsets.

Options, in increasing quality and effort:

1. Signal processing only. Constant-Q or multi-resolution STFT, harmonic summation / iterative
   estimate-and-cancel of the strongest fundamental (Klapuri), or NMF with a harmonic dictionary (one
   template per semitone, several per instrument register). Onsets from spectral flux per pitch band. Works
   on clean piano and guitar, confuses octaves and fifths in dense chords.
2. A small neural transcription model run through ONNX Runtime (onset-and-frames style piano transcription
   or a general multi-instrument "basic pitch"-style model). Much better note lists for little code. Costs:
   a runtime dependency (ONNX Runtime is MIT), model weights with their own licence, binary size, and
   CPU-only inference time. The user's OpenTune fork next door already ships ONNX Runtime integration that
   can serve as a pattern.
3. Both: neural note list, signal-processing refinement of exact pitch (cents) and partial amplitudes.

Recommendation: 3. Transcription quality is the user-visible bottleneck, and note assignment mode exists in
the reference precisely because detection is never fully right.

### 4.2 Decomposition into per-note audio

Given the note list, split the audio so each note has its own component and the sum of all components plus a
residual reproduces the source exactly (this keeps the "unedited equals source" rule).

- Sinusoidal partial tracking: track peaks in a high-resolution STFT, assign each partial to the note whose
  harmonic series it fits (inharmonicity model for piano: f_k = k f0 sqrt(1 + B k^2)). Partials claimed by two
  notes (octaves, fifths share harmonics) are split by amplitude using each note's expected spectral envelope
  from its unshared partials. Output per note: partial tracks (frequency, amplitude, phase over time). The
  residual (source minus all resynthesised partials) carries transients, noise and anything undetected.
- Or soft masking: per-note time-frequency masks (Wiener-style from the harmonic model), applied to the STFT.
  Simpler and exactly reconstructing, but pitch-shifting a masked component needs a phase vocoder and smears
  more than moving explicit partials.

Recommendation: partial tracks for the tonal part, plus a per-note share of the transient residual around its
onset (hammer and pick noise must move with the note when it is shifted in time). `PartialSet` holds the
partial tracks, the note-to-partial assignment and the residual.

### 4.3 Resynthesis with edits

- Pitch: scale a note's partial frequencies; keep the spectral envelope by re-reading amplitudes from the
  note's envelope at the new frequencies (formant preservation), or move the envelope for formant edits.
  Phase continuity is by integrating frequency; lock phases at onsets to keep attacks sharp.
- Time: resample the partial tracks' time axis; transient share is moved, not stretched.
- Level, fades, mute: scale the note's component.
- Unedited notes are not resynthesised at all: output = source − (original component of edited notes) +
  (edited component). This bounds artefacts to what was actually changed and gives exact identity when
  nothing is edited.
- Chunk independence: oscillator phases must be a function of absolute time, not of where rendering started.
  Store phase at fixed anchor points per partial.

The decaying / sustained distinction is mostly about onset handling and envelope modelling: decaying sources
have a hard transient and exponentially falling partials (a stretched note should lengthen its tail, not
repeat the attack); sustained sources have soft onsets and amplitude that can be held.

### 4.4 Edit operations and UI

- Overlap rules per algorithm (section 3).
- Note assignment mode: activate / deactivate candidate notes (candidates below the detection threshold are
  kept in the analysis result, drawn hollow), split, merge, re-slice to grid, "connected sequence". Every such
  change re-runs partial assignment for the affected time span only.
- A detection-sensitivity control that shows more or fewer candidates.
- Slides: partials whose frequency glides between two notes are drawn as transition lines and assigned to the
  note they end in.

### 4.5 Order of work

1. Model changes and overlap-aware edit operations, tested with hand-made overlapping notes.
2. Decomposition and renderer on synthetic chords where ground truth is known: identity, single-note mute
   (measure leakage in dB), single-note shift.
3. Detection (start with the signal-processing version so the pipeline is complete, then the model).
4. UI: stacked drawing and hit-testing, then note assignment mode.
5. Real material: clean guitar and piano first. Define acceptance as numbers: leakage when muting one chord
   tone, and pitch accuracy of a shifted tone, on a fixed test set.

## 5. Building the sound editor

### 5.1 Monophonic tracks (does not need section 4)

For single-voice tracks the pitch is known per period, so harmonics can be addressed directly:

- In the existing renderer, add a spectral stage per analysis grain: FFT of the pitch-synchronous grain,
  multiply bin groups around k·f0 by the harmonic gain for k (harmonics panel), multiply by the fixed-frequency
  EQ curve, apply macro shaping, inverse FFT, overlap-add as before. Unvoiced material passes the EQ only.
- Macros: brilliance = tilt toward high harmonics; contour = raise each harmonic's deviation from a smoothed
  envelope to a power (0 flattens, above 1 exaggerates, negative inverts); formants = shift of the envelope.
- Synth envelopes: breakpoint curves over normalised note time scaling spectrum tilt, formant shift and
  amplitude; "resynthesize" amounts crossfade from the recorded per-period amplitudes to an averaged (static)
  spectrum per note, which gives the synthetic, vocoder-like sound of the reference.
- Display: the bars show the track's average level per harmonic, measured once in `prepareSource`.

This is a contained piece of work (one DSP stage, one model struct, one panel) and is the sensible first step.

### 5.2 Polyphonic tracks

Same controls, applied to each note's partial amplitudes from section 4.2 instead of to FFT bins, so harmonic
k of every note is scaled regardless of which notes overlap. Falls out almost for free once partial tracks
exist.

### 5.3 UI

Bottom dock with tabs (low partials, harmonics, high partials, EQ, synth), optional two-panel split, bypass.
Bars are draggable individually and as a group with a modifier; a menu offers reset, copy, paste, clear,
randomise and "show all". Envelopes are breakpoint editors with add / move / remove. All state is per track
and goes through the session's edit entry point so it is undoable and saved with the project.

## 6. Also not in v1

Smaller items from the reference that are outside the "core + studio extras" scope and are not covered above:

- ARA2 integration (planned as the next step after v1; the engine keeps host transfer as the fallback path).
- Audio-to-MIDI export of the detected notes.
- Editing tempo by re-interpreting the detected beat grid of free-tempo recordings (v1 edits the tempo map;
  it does not re-detect bar lines interactively).
- Per-edition feature gating (the reference sells four tiers; VibeMelo has one).
