#pragma once
// Timelines: layered tracks plus export settings.
//
// The "main" track is the [sequence]: block IDs played one after the other. Other tracks hold
// clips placed freely in time (block ID + start). Tracks are kept in priority order, first on
// top: where a higher track has a clip with a picture it covers the tracks below; the audio of
// every unmuted track is mixed. Entries and clips hold only block IDs, never copies of block data.
// Engine indices are 0-based; the CLI shows and accepts 1-based positions.

#include <stdbool.h>
#include <stdint.h>
#include "ffmpeg.h"
#include "util.h"


#define TIMELINE_MAIN_TRACK     "main"
#define TIMELINE_MAX_TRACKS     16

typedef struct {
    char    block[ID_LEN];
    int64_t start_ms;           // Timeline time where the clip starts
} Timeline_Clip;

typedef struct {
    char            id[ID_LEN];
    char            name[NAME_LEN];
    float           volume;     // 0..2
    bool            muted;
    Timeline_Clip   *clips;     // Sorted by start, never overlapping (empty for "main")
    int             clip_count;
    int             clip_cap;
} Timeline_Track;

typedef struct {
    char                    id[ID_LEN];         // File stem: timelines/<id>.ini
    char                    name[NAME_LEN];
    char                    ini_path[PATH_LEN];
    char                    (*entries)[ID_LEN];
    int                     entry_count;
    int                     entry_cap;
    Ffmpeg_ExportSettings   export;
    Timeline_Track          tracks[TIMELINE_MAX_TRACKS];    // Priority order, first on top; has "main"
    int                     track_count;
} Timeline;

// Where a timeline timestamp lands.
typedef struct {
    int     entry;          // Entry index, -1 when out of range
    int64_t entry_start_ms; // Timeline time where this entry begins
    int64_t offset_ms;      // Offset inside the entry
    int64_t source_ms;      // Timestamp in the source media
    void    *block;         // Block*
    void    *media;         // Media*
} Timeline_Position;

bool    Timeline_LoadFile(const char *ini_path, Timeline *timeline);
bool    Timeline_Save(Project *project, Timeline *timeline);
void    Timeline_FreeEntries(Timeline *timeline);

Timeline *Timeline_Find(Project *project, const char *id);
bool    Timeline_Create(Project *project, const char *id, const char *name);
bool    Timeline_Delete(Project *project, const char *id);
bool    Timeline_Insert(Project *project, Timeline *timeline, int index, const char *block_id);
bool    Timeline_Append(Project *project, Timeline *timeline, const char *block_id);
bool    Timeline_Remove(Project *project, Timeline *timeline, int index);
bool    Timeline_Move(Project *project, Timeline *timeline, int from, int to);
bool    Timeline_DuplicateEntry(Project *project, Timeline *timeline, int index);
bool    Timeline_SplitEntry(Project *project, Timeline *timeline, int index, int64_t offset_ms);
// Replaces every use of block `old_id` by `new_id` in every timeline. Returns the number of
// entries changed, or -1 with Error_Set.
int     Timeline_ReplaceBlock(Project *project, const char *old_id, const char *new_id);
bool    Timeline_TrimEntry(Project *project, Timeline *timeline, int index, int64_t start_ms, int64_t end_ms);

// Length of the longest track.
int64_t Timeline_Duration(Project *project, const Timeline *timeline);
int64_t Timeline_SequenceDuration(Project *project, const Timeline *timeline);

// > TRACKS
int     Timeline_FindTrack(const Timeline *timeline, const char *track_id);
int     Timeline_MainTrack(const Timeline *timeline);
// New empty track on top (wanted_id NULL: track01, track02, ...).
bool    Timeline_AddTrack(Project *project, Timeline *timeline, const char *wanted_id, const char *name);
// Refuses a track with clips unless `force`; "main" cannot be removed.
bool    Timeline_RemoveTrack(Project *project, Timeline *timeline, const char *track_id, bool force);
// Moves a track to priority `position` (0 = top).
bool    Timeline_MoveTrack(Project *project, Timeline *timeline, const char *track_id, int position);
bool    Timeline_SetTrack(Project *project, Timeline *timeline, const char *track_id, const char *name, float volume, bool muted);
// Clips: refused when they would overlap another clip of the track. Returns the clip index.
int     Timeline_AddClip(Project *project, Timeline *timeline, const char *track_id, const char *block_id, int64_t start_ms);
bool    Timeline_MoveClip(Project *project, Timeline *timeline, const char *track_id, int index, int64_t start_ms);
bool    Timeline_RemoveClip(Project *project, Timeline *timeline, const char *track_id, int index);
int64_t Timeline_ClipEnd(Project *project, const Timeline_Clip *clip);
// Clip of a track playing at `time_ms` (-1 if none; for "main" the sequence entry).
int     Timeline_TrackClipAt(Project *project, const Timeline *timeline, int track, int64_t time_ms);
// One track as playable segments covering [0, total_ms): gaps are segments with an empty path
// and neither video nor audio. `strict` refuses unknown blocks and missing media (export).
bool    Timeline_TrackSegments(Project *project, const Timeline *timeline, int track, int64_t total_ms, bool strict,
                               Ffmpeg_Segment **out_segments, int *out_count);
// Fills an export job: one sequence (segments) for a timeline with only "main", otherwise one
// layer per track, bottom to top.
bool    Timeline_PrepareExport(Project *project, const Timeline *timeline, Ffmpeg_Export *job);
int64_t Timeline_EntryStart(Project *project, const Timeline *timeline, int index);
bool    Timeline_Resolve(Project *project, const Timeline *timeline, int64_t time_ms, Timeline_Position *out);
bool    Timeline_BuildSegments(Project *project, const Timeline *timeline, Ffmpeg_Segment **out_segments, int *out_count);
