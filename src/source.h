#pragma once
// What a player can play: one media, one block, or a whole timeline. These helpers turn a
// source into segments for the player, map a player time back to the source media, and make
// blocks from a range of any source. Used by the GUI players and by the CLI.

#include <stdbool.h>
#include <stdint.h>
#include "ffmpeg.h"
#include "project.h"

typedef enum {
    ESource_None,
    ESource_Media,          // Player time == media time
    ESource_Block,          // Player time == offset inside the block
    ESource_Timeline        // Player time == timeline time
} ESource;

typedef struct {
    Ffmpeg_Segment  *segments;      // Owned; missing media plays as black + silence
    int             count;
    int64_t         duration_ms;
    int             width;          // Image size: media size, or the timeline's export size
    int             height;
    char            fps[32];        // Rational: media rate, or the timeline's export rate
} Source_Info;

typedef struct {
    Media   *media;                 // NULL when the block's media is unknown
    Block   *block;                 // NULL for media sources
    int     entry;                  // Timeline entry index, -1 otherwise
    int64_t entry_start_ms;         // Timeline time where the entry starts
    int64_t source_ms;              // Time in the source media
} Source_Position;

const char *Source_Name(ESource type);
bool        Source_Parse(const char *text, ESource *out);
bool        Source_Exists(Project *project, ESource type, const char *id);

bool        Source_Build(Project *project, ESource type, const char *id, Source_Info *out);
void        Source_Free(Source_Info *info);
bool        Source_Resolve(Project *project, ESource type, const char *id, int64_t time_ms, Source_Position *out);

// Creates permanent blocks for [a_ms, b_ms) of a source: one block for a media or block source,
// one per entry crossed for a timeline (each a range of that entry's own media). Pieces shorter
// than `min_ms` are skipped. Returns the number created (0 with an error set on failure); the
// ids are written to out_ids (up to max_ids).
int         Source_CreateBlocks(Project *project, ESource type, const char *id, int64_t a_ms, int64_t b_ms,
                                const char *name, int64_t min_ms, char (*out_ids)[ID_LEN], int max_ids);
