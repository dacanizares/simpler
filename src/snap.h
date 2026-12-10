#pragma once
// Snapping for the compositor's mouse edits, without any drawing: a list of target times (clip
// edges of every track, playhead, A/B marks, timeline start), optional grids (1 s, 0.5 s, the
// export frames) and the dragged edges in, the shift that puts the nearest edge on the nearest
// target out. Also frame arithmetic on a grid whose step is not a whole number of ms (29.97 fps).

#include <stdbool.h>
#include <stdint.h>
#include "timeline.h"

typedef struct {
    int64_t *times;
    int     count;
    int     cap;
} Snap_Targets;

typedef struct {
    int64_t shift;          // Add it to every dragged edge
    int64_t target;         // Time the matched edge lands on
    bool    on_target;      // A listed target (clip edge, playhead...), not a grid line
} Snap_Match;

void    Snap_Clear(Snap_Targets *targets);         // Empties the list, keeps the memory
void    Snap_Free(Snap_Targets *targets);
bool    Snap_Add(Snap_Targets *targets, int64_t time_ms);
// Starts and ends of the main track's entries and of every track clip. The clip being edited is
// left out: `skip_track` (track index, -1 = none) and `skip_index` (entry or clip index there).
bool    Snap_AddTimelineEdges(Snap_Targets *targets, Project *project, const Timeline *timeline, int skip_track, int skip_index);
// How many targets are exactly at `time_ms`.
int     Snap_Count(const Snap_Targets *targets, int64_t time_ms);
// The nearest target or grid line to any of the edges, within `threshold_ms`. False: no snap.
bool    Snap_Find(const Snap_Targets *targets, const double *grid_steps, int grid_count,
                  const int64_t *edges, int edge_count, int64_t threshold_ms, Snap_Match *out);
// Last target before / first after `time_ms` (strictly). False when there is none.
bool    Snap_Previous(const Snap_Targets *targets, int64_t time_ms, int64_t *out);
bool    Snap_Next(const Snap_Targets *targets, int64_t time_ms, int64_t *out);

// > GRID
// Grid lines are at llround(k * step_ms), k >= 0 (step 1000 / fps: frame boundaries).
int64_t Snap_GridTime(int64_t k, double step_ms);
// Index of the last grid line at or before `time_ms`.
int64_t Snap_GridIndex(int64_t time_ms, double step_ms);
int64_t Snap_GridNearest(int64_t time_ms, double step_ms);
// `count` grid lines later (> 0) or earlier (< 0); from between two lines the first step goes to
// the neighbouring line. Never before 0.
int64_t Snap_GridStep(int64_t time_ms, double step_ms, int count);
// Milliseconds per frame of a timeline's export fps (40 for 25 fps; 1000 / 30 when it is unset).
double  Snap_FrameMs(const Timeline *timeline);
// < GRID
