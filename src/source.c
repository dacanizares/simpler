#include "source.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// > NAMES
const char *Source_Name(ESource type)
{
    switch (type) {
    case ESource_Media:    return "media";
    case ESource_Block:    return "block";
    case ESource_Timeline: return "timeline";
    case ESource_None:     break;
    }
    return "none";
}

bool Source_Parse(const char *text, ESource *out)
{
    if (text == NULL) return false;
    if (strcmp(text, "media") == 0)    { *out = ESource_Media;    return true; }
    if (strcmp(text, "block") == 0)    { *out = ESource_Block;    return true; }
    if (strcmp(text, "timeline") == 0) { *out = ESource_Timeline; return true; }
    if (strcmp(text, "none") == 0)     { *out = ESource_None;     return true; }
    Error_Set("unknown source type '%s' (use media, block or timeline)", text);
    return false;
}

bool Source_Exists(Project *project, ESource type, const char *id)
{
    switch (type) {
    case ESource_Media:    return Media_Find(project, id) != NULL;
    case ESource_Block:    return Block_Find(project, id) != NULL;
    case ESource_Timeline: return Timeline_Find(project, id) != NULL;
    case ESource_None:     break;
    }
    return false;
}
// < NAMES

// > BUILD
static Ffmpeg_Segment SegmentFor(const Media *media, int64_t start_ms, int64_t end_ms)
{
    Ffmpeg_Segment segment = { 0 };
    segment.start_ms = start_ms;
    segment.end_ms   = end_ms;
    if (media == NULL) return segment;
    Util_CopyString(segment.path, sizeof(segment.path), media->path);
    segment.has_video = media->has_video && !media->missing;
    segment.has_audio = media->has_audio && !media->missing;
    segment.channels  = media->channels;
    return segment;
}

static void SetImage(Source_Info *out, const Media *media)
{
    out->width  = media != NULL && media->width > 0 ? media->width : 1280;
    out->height = media != NULL && media->height > 0 ? media->height : 720;
    Util_CopyString(out->fps, sizeof(out->fps), media != NULL && media->fps[0] ? media->fps : "30/1");
}

bool Source_Build(Project *project, ESource type, const char *id, Source_Info *out)
{
    *out = (Source_Info){ 0 };
    if (type == ESource_Media) {
        Media *media = Media_Find(project, id);
        if (media == NULL) { Error_Set("unknown media '%s'", id); return false; }
        out->segments    = calloc(1, sizeof(Ffmpeg_Segment));
        out->segments[0] = SegmentFor(media, 0, media->duration_ms > 0 ? media->duration_ms : 1000);
        out->count       = 1;
        SetImage(out, media);
    } else if (type == ESource_Block) {
        Block *block = Block_Find(project, id);
        if (block == NULL) { Error_Set("unknown block '%s'", id); return false; }
        if (Block_Duration(block) <= 0) { Error_Set("block '%s' is empty", id); return false; }
        Media *media     = Media_Find(project, block->media_id);
        out->segments    = calloc(1, sizeof(Ffmpeg_Segment));
        out->segments[0] = SegmentFor(media, block->start_ms, block->end_ms);
        out->count       = 1;
        SetImage(out, media);
    } else if (type == ESource_Timeline) {
        Timeline *timeline = Timeline_Find(project, id);
        if (timeline == NULL) { Error_Set("unknown timeline '%s'", id); return false; }
        if (timeline->track_count > 1) {
            // Layered: the main track, padded with a gap to the length of the longest track (the
            // GUI plays the other tracks in players of their own, kept in sync with this one).
            int main_track = Timeline_MainTrack(timeline);
            if (!Timeline_TrackSegments(project, timeline, main_track, Timeline_Duration(project, timeline), false, &out->segments, &out->count)) return false;
            out->width  = timeline->export.width;
            out->height = timeline->export.height;
            Util_CopyString(out->fps, sizeof(out->fps), timeline->export.fps);
            for (int i = 0; i < out->count; i++) out->duration_ms += out->segments[i].end_ms - out->segments[i].start_ms;
            return true;
        }
        out->segments = calloc((size_t)(timeline->entry_count > 0 ? timeline->entry_count : 1), sizeof(Ffmpeg_Segment));
        for (int i = 0; i < timeline->entry_count; i++) {
            Block *block = Block_Find(project, timeline->entries[i]);
            if (block == NULL || Block_Duration(block) <= 0) continue;
            out->segments[out->count++] = SegmentFor(Media_Find(project, block->media_id), block->start_ms, block->end_ms);
        }
        out->width  = timeline->export.width;
        out->height = timeline->export.height;
        Util_CopyString(out->fps, sizeof(out->fps), timeline->export.fps);
    } else {
        Error_Set("no source");
        return false;
    }
    for (int i = 0; i < out->count; i++) out->duration_ms += out->segments[i].end_ms - out->segments[i].start_ms;
    return true;
}

void Source_Free(Source_Info *info)
{
    free(info->segments);
    *info = (Source_Info){ 0 };
}
// < BUILD

// > RESOLVE
bool Source_Resolve(Project *project, ESource type, const char *id, int64_t time_ms, Source_Position *out)
{
    *out = (Source_Position){ .entry = -1 };
    if (type == ESource_Media) {
        out->media = Media_Find(project, id);
        out->source_ms = time_ms;
        if (out->media == NULL) Error_Set("unknown media '%s'", id);
        return out->media != NULL;
    }
    if (type == ESource_Block) {
        out->block = Block_Find(project, id);
        if (out->block == NULL) { Error_Set("unknown block '%s'", id); return false; }
        out->media     = Media_Find(project, out->block->media_id);
        out->source_ms = out->block->start_ms + time_ms;
        return true;
    }
    if (type == ESource_Timeline) {
        Timeline *timeline = Timeline_Find(project, id);
        Timeline_Position position;
        if (timeline == NULL) { Error_Set("unknown timeline '%s'", id); return false; }
        if (!Timeline_Resolve(project, timeline, time_ms, &position)) return false;
        out->entry          = position.entry;
        out->entry_start_ms = position.entry_start_ms;
        out->source_ms      = position.source_ms;
        out->block          = position.block;
        out->media          = position.media;
        return true;
    }
    Error_Set("no source");
    return false;
}
// < RESOLVE

// > BLOCKS FROM RANGES
typedef struct {
    char    media_id[ID_LEN];
    char    base[ID_LEN];
    int64_t start_ms;
    int64_t end_ms;
} Piece;

int Source_CreateBlocks(Project *project, ESource type, const char *id, int64_t a_ms, int64_t b_ms,
                        const char *name, int64_t min_ms, char (*out_ids)[ID_LEN], int max_ids)
{
    if (b_ms <= a_ms || a_ms < 0) {
        Error_Set("invalid range %lld..%lld ms: A must be before B", (long long)a_ms, (long long)b_ms);
        return 0;
    }
    // Collect the pieces first: creating blocks reallocates the project's block array.
    Piece *pieces = NULL;
    int count = 0;
    if (type == ESource_Media || type == ESource_Block) {
        Source_Position position;
        if (!Source_Resolve(project, type, id, a_ms, &position)) return 0;
        if (position.media == NULL) { Error_Set("source '%s' has no known media", id); return 0; }
        pieces = calloc(1, sizeof(Piece));
        Util_CopyString(pieces[0].media_id, sizeof(pieces[0].media_id), position.media->id);
        snprintf(pieces[0].base, sizeof(pieces[0].base), "%.50s_ab", type == ESource_Block ? id : position.media->id);
        pieces[0].start_ms = position.source_ms;
        pieces[0].end_ms   = position.source_ms + (b_ms - a_ms);
        count = 1;
    } else if (type == ESource_Timeline) {
        Timeline *timeline = Timeline_Find(project, id);
        if (timeline == NULL) { Error_Set("unknown timeline '%s'", id); return 0; }
        pieces = calloc((size_t)(timeline->entry_count > 0 ? timeline->entry_count : 1), sizeof(Piece));
        int64_t entry_start = 0;
        for (int i = 0; i < timeline->entry_count; i++) {
            Block *block = Block_Find(project, timeline->entries[i]);
            if (block == NULL) continue;
            int64_t entry_end = entry_start + Block_Duration(block);
            int64_t from = a_ms > entry_start ? a_ms : entry_start;
            int64_t to   = b_ms < entry_end ? b_ms : entry_end;
            if (to - from >= (min_ms > 0 ? min_ms : 1)) {
                Piece *piece = &pieces[count++];
                Util_CopyString(piece->media_id, sizeof(piece->media_id), block->media_id);
                snprintf(piece->base, sizeof(piece->base), "%.50s_ab", block->id);
                piece->start_ms = block->start_ms + (from - entry_start);
                piece->end_ms   = block->start_ms + (to - entry_start);
            }
            entry_start = entry_end;
        }
    } else {
        Error_Set("no source");
        return 0;
    }

    int created = 0;
    for (int i = 0; i < count; i++) {
        if (pieces[i].end_ms - pieces[i].start_ms < (min_ms > 0 ? min_ms : 1)) continue;
        char block_id[ID_LEN], block_name[NAME_LEN];
        if (!Block_UniqueId(project, pieces[i].base, block_id, sizeof(block_id))) break;
        if (name != NULL && name[0] != '\0' && count == 1) Util_CopyString(block_name, sizeof(block_name), name);
        else if (name != NULL && name[0] != '\0')          snprintf(block_name, sizeof(block_name), "%.100s (%d)", name, created + 1);
        else                                               Util_CopyString(block_name, sizeof(block_name), block_id);
        if (!Block_Create(project, pieces[i].media_id, block_id, pieces[i].start_ms, pieces[i].end_ms, block_name)) break;
        if (created < max_ids && out_ids != NULL) Util_CopyString(out_ids[created], ID_LEN, block_id);
        created++;
    }
    if (created == 0 && count == 0) Error_Set("the range %lld..%lld ms contains no source media", (long long)a_ms, (long long)b_ms);
    free(pieces);
    return created;
}
// < BLOCKS FROM RANGES
