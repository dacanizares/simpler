#pragma once
// Timelines: an ordered list of block IDs plus export settings.
// Entries hold only the block ID, never copies of block data.
// Engine indices are 0-based; the CLI shows and accepts 1-based positions.

#include <stdbool.h>
#include <stdint.h>
#include "ffmpeg.h"
#include "util.h"


typedef struct {
    char                    id[ID_LEN];         // File stem: timelines/<id>.ini
    char                    name[NAME_LEN];
    char                    ini_path[PATH_LEN];
    char                    (*entries)[ID_LEN];
    int                     entry_count;
    int                     entry_cap;
    Ffmpeg_ExportSettings   export;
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

int64_t Timeline_Duration(Project *project, const Timeline *timeline);
int64_t Timeline_EntryStart(Project *project, const Timeline *timeline, int index);
bool    Timeline_Resolve(Project *project, const Timeline *timeline, int64_t time_ms, Timeline_Position *out);
bool    Timeline_BuildSegments(Project *project, const Timeline *timeline, Ffmpeg_Segment **out_segments, int *out_count);
