#pragma once
// Exact frame identification.
//
// A frame index lists the real presentation timestamps of every video frame of a media file
// (read with ffprobe, relative to the file's start time, like -ss). Frame numbers and frame
// times come from it, never from the nominal frame rate, so variable-frame-rate media is exact.
// Indexes are immutable once built and shared by every player through a small cache that builds
// them on a background thread.

#include <stdbool.h>
#include <stdint.h>
#include "source.h"

typedef struct {
    char    path[PATH_LEN];
    double  *pts_ms;        // Sorted presentation timestamps, ms from the media start
    int     count;
} Frame_Index;

bool    Frame_BuildIndex(const char *path, Frame_Index *index);     // Blocking (runs ffprobe)
void    Frame_FreeIndex(Frame_Index *index);
// Frame shown at `time_ms` (the last frame starting at or before it), or -1.
int     Frame_IndexAt(const Frame_Index *index, double time_ms);

// Non-blocking shared cache: returns the index when built, otherwise queues it and returns NULL.
// *failed is set when the index cannot be built (no video, unreadable file).
const Frame_Index *Frame_CacheGet(const char *path, bool *failed);
void    Frame_CacheShutdown(void);

typedef struct {
    ESource source_type;
    char    source_id[ID_LEN];
    int64_t player_ms;          // Time in the player (timeline or block time)
    char    media_id[ID_LEN];
    char    file[PATH_LEN];     // As written in the media INI
    char    fps[32];
    int     width;
    int     height;
    int64_t source_ms;          // Requested time in the source media
    bool    exact;              // frame_index and pts come from the frame index
    int     frame_index;        // -1 when unknown
    double  pts_ms;             // Decoded presentation timestamp of that frame
    char    block_id[ID_LEN];
    int     entry;              // Timeline entry (0-based), -1 otherwise
} Frame_Info;

// Fills `info` for a player time of a source. `index` may be NULL (then the frame is not exact).
bool    Frame_Describe(Project *project, ESource type, const char *id, int64_t player_ms, const Frame_Index *index, Frame_Info *info);
// Machine- and human-readable INI text (caller frees).
char   *Frame_FormatInfo(const Frame_Info *info);
