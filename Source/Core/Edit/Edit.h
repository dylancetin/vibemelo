// Everything in the edit layer. See EditResult.h for the conventions.
//
//   EditResult.h  result type, constants          Drag.h        snapshots, drag-as-absolute-change helpers
//   MusicMath.h   names, scales, tunings, snap    Chords.h      chord symbols, chord tones, chord scales
//   TimeGrid.h    bars/beats, grid, tempo edits   NoteOps.h     pitch, level, time, structure, reset
//   Selection.h   selection queries               Clipboard.h   copy / cut / paste
//   TrackOps.h    tracks                          Macros.h      correct pitch, quantize, leveling, sibilants
//   ContextOps.h  key, tuning, chord track        Validate.h    invariant checks
#pragma once
#include "Core/Edit/Chords.h"
#include "Core/Edit/Clipboard.h"
#include "Core/Edit/ContextOps.h"
#include "Core/Edit/Drag.h"
#include "Core/Edit/EditResult.h"
#include "Core/Edit/Macros.h"
#include "Core/Edit/MusicMath.h"
#include "Core/Edit/NoteOps.h"
#include "Core/Edit/Selection.h"
#include "Core/Edit/TimeGrid.h"
#include "Core/Edit/TrackOps.h"
#include "Core/Edit/Validate.h"
