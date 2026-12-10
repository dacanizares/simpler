#include "snap.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "block.h"
#include "ffmpeg.h"

// > TARGETS
void Snap_Clear(Snap_Targets *targets)
{
    targets->count = 0;
}

void Snap_Free(Snap_Targets *targets)
{
    free(targets->times);
    *targets = (Snap_Targets){ 0 };
}

bool Snap_Add(Snap_Targets *targets, int64_t time_ms)
{
    if (time_ms < 0) return false;
    ARRAY_RESERVE_ONE(targets->times, targets->count, targets->cap);
    targets->times[targets->count++] = time_ms;
    return true;
}

bool Snap_AddTimelineEdges(Snap_Targets *targets, Project *project, const Timeline *timeline, int skip_track, int skip_index)
{
    int main_track = Timeline_MainTrack(timeline);
    // Main track: the entries follow each other from 0.
    int64_t start = 0;
    for (int i = 0; i < timeline->entry_count; i++) {
        Block *block = Block_Find(project, timeline->entries[i]);
        int64_t end = start + (block != NULL ? Block_Duration(block) : 0);
        if (!(skip_track == main_track && skip_index == i)) {
            Snap_Add(targets, start);
            Snap_Add(targets, end);
        }
        start = end;
    }
    for (int t = 0; t < timeline->track_count; t++) {
        const Timeline_Track *track = &timeline->tracks[t];
        for (int c = 0; c < track->clip_count; c++) {
            if (t == skip_track && c == skip_index) continue;
            Snap_Add(targets, track->clips[c].start_ms);
            Snap_Add(targets, Timeline_ClipEnd(project, &track->clips[c]));
        }
    }
    return true;
}

int Snap_Count(const Snap_Targets *targets, int64_t time_ms)
{
    int count = 0;
    for (int i = 0; i < targets->count; i++) {
        if (targets->times[i] == time_ms) count++;
    }
    return count;
}

static int64_t Distance(int64_t a, int64_t b)
{
    return a > b ? a - b : b - a;
}

bool Snap_Find(const Snap_Targets *targets, const double *grid_steps, int grid_count,
               const int64_t *edges, int edge_count, int64_t threshold_ms, Snap_Match *out)
{
    bool found = false;
    int64_t best = threshold_ms + 1;
    for (int e = 0; e < edge_count; e++) {
        // Listed targets first: a grid line wins only when it is strictly nearer.
        for (int i = 0; targets != NULL && i < targets->count; i++) {
            int64_t distance = Distance(targets->times[i], edges[e]);
            if (distance < best) {
                best  = distance;
                *out  = (Snap_Match){ targets->times[i] - edges[e], targets->times[i], true };
                found = true;
            }
        }
    }
    for (int e = 0; e < edge_count; e++) {
        for (int g = 0; g < grid_count; g++) {
            if (grid_steps[g] <= 0) continue;
            int64_t line = Snap_GridNearest(edges[e], grid_steps[g]);
            int64_t distance = Distance(line, edges[e]);
            if (distance < best) {
                best  = distance;
                *out  = (Snap_Match){ line - edges[e], line, false };
                found = true;
            }
        }
    }
    return found;
}

bool Snap_Previous(const Snap_Targets *targets, int64_t time_ms, int64_t *out)
{
    bool found = false;
    for (int i = 0; i < targets->count; i++) {
        int64_t t = targets->times[i];
        if (t < time_ms && (!found || t > *out)) { *out = t; found = true; }
    }
    return found;
}

bool Snap_Next(const Snap_Targets *targets, int64_t time_ms, int64_t *out)
{
    bool found = false;
    for (int i = 0; i < targets->count; i++) {
        int64_t t = targets->times[i];
        if (t > time_ms && (!found || t < *out)) { *out = t; found = true; }
    }
    return found;
}
// < TARGETS

// > GRID
int64_t Snap_GridTime(int64_t k, double step_ms)
{
    return (int64_t)llround((double)k * step_ms);
}

int64_t Snap_GridIndex(int64_t time_ms, double step_ms)
{
    if (step_ms <= 0 || time_ms <= 0) return 0;
    int64_t k = (int64_t)floor((double)time_ms / step_ms);
    // Lines are rounded to whole ms: correct the estimate against them.
    while (k > 0 && Snap_GridTime(k, step_ms) > time_ms) k--;
    while (Snap_GridTime(k + 1, step_ms) <= time_ms) k++;
    return k;
}

int64_t Snap_GridNearest(int64_t time_ms, double step_ms)
{
    if (step_ms <= 0) return time_ms;
    int64_t k = Snap_GridIndex(time_ms, step_ms);
    int64_t before = Snap_GridTime(k, step_ms), after = Snap_GridTime(k + 1, step_ms);
    return time_ms - before <= after - time_ms ? before : after;
}

int64_t Snap_GridStep(int64_t time_ms, double step_ms, int count)
{
    if (step_ms <= 0 || count == 0) return time_ms;
    int64_t k = Snap_GridIndex(time_ms, step_ms);
    bool on_line = Snap_GridTime(k, step_ms) == time_ms;
    // Later: line k is behind us, so k + count. Earlier from between lines: line k is the first step.
    int64_t target = count > 0 ? k + count : (on_line ? k + count : k + count + 1);
    if (target < 0) target = 0;
    return Snap_GridTime(target, step_ms);
}

double Snap_FrameMs(const Timeline *timeline)
{
    double fps = timeline != NULL ? Ffmpeg_ParseRational(timeline->export.fps) : 0.0;
    return fps > 0.0 ? 1000.0 / fps : 1000.0 / 30.0;
}
// < GRID
