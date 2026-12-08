#include "timeline.h"
#include "ini.h"
#include "project.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// > PERSISTENCE
typedef struct {
    long    order;
    int     file_index;
    char    block_id[ID_LEN];
} SequenceItem;

static int CompareSequence(const void *a, const void *b)
{
    const SequenceItem *left  = a;
    const SequenceItem *right = b;
    if (left->order != right->order) return left->order < right->order ? -1 : 1;
    return left->file_index - right->file_index;
}

static void LoadExportSettings(const Ini *ini, Ffmpeg_ExportSettings *settings)
{
    *settings = Ffmpeg_DefaultExportSettings();
    int64_t number = 0;
    if (Ini_GetInt64(ini, "export", "width", &number))         settings->width = (int)number;
    if (Ini_GetInt64(ini, "export", "height", &number))        settings->height = (int)number;
    if (Ini_GetInt64(ini, "export", "crf", &number))           settings->crf = (int)number;
    if (Ini_GetInt64(ini, "export", "audio_bitrate", &number)) settings->audio_bitrate_k = (int)number;
    if (Ini_GetInt64(ini, "export", "sample_rate", &number))   settings->sample_rate = (int)number;
    if (Ini_GetInt64(ini, "export", "max_inputs", &number))    settings->max_inputs = (int)number;
    if (Ini_GetInt64(ini, "export", "memory_limit_mb", &number)) settings->memory_limit_mb = (int)number;
    Util_CopyString(settings->fps,         sizeof(settings->fps),         Ini_GetOr(ini, "export", "fps", settings->fps));
    Util_CopyString(settings->video_codec, sizeof(settings->video_codec), Ini_GetOr(ini, "export", "codec", settings->video_codec));
    Util_CopyString(settings->preset,      sizeof(settings->preset),      Ini_GetOr(ini, "export", "preset", settings->preset));
    Util_CopyString(settings->audio_codec, sizeof(settings->audio_codec), Ini_GetOr(ini, "export", "audio_codec", settings->audio_codec));
}

bool Timeline_LoadFile(const char *ini_path, Timeline *timeline)
{
    Ini ini;
    if (!Ini_Load(&ini, ini_path)) return false;

    *timeline = (Timeline){ 0 };
    Util_CopyString(timeline->ini_path, sizeof(timeline->ini_path), ini_path);
    Util_StemName(timeline->id, sizeof(timeline->id), ini_path);
    Util_CopyString(timeline->name, sizeof(timeline->name), Ini_GetOr(&ini, "timeline", "name", timeline->id));
    LoadExportSettings(&ini, &timeline->export);

    // [sequence] keys are ordering numbers; entries are played in numeric key order.
    SequenceItem *items = NULL;
    int count = 0, cap = 0;
    bool ok = true;
    for (int i = 0; i < ini.count; i++) {
        Ini_Line *line = &ini.lines[i];
        if (line->type != EIni_Line_Pair || strcmp(line->section, "sequence") != 0) continue;
        char *end = NULL;
        long order = strtol(line->key, &end, 10);
        if (end == line->key || *end != '\0') {
            Error_Set("%s: sequence key '%s' must be a number", ini_path, line->key);
            ok = false;
            break;
        }
        ARRAY_RESERVE_ONE(items, count, cap);
        items[count].order      = order;
        items[count].file_index = i;
        Util_CopyString(items[count].block_id, ID_LEN, line->value);
        count++;
    }
    Ini_Free(&ini);
    if (!ok) {
        free(items);
        return false;
    }
    if (count > 1) qsort(items, (size_t)count, sizeof(SequenceItem), CompareSequence);
    for (int i = 0; i < count; i++) {
        ARRAY_RESERVE_ONE(timeline->entries, timeline->entry_count, timeline->entry_cap);
        Util_CopyString(timeline->entries[timeline->entry_count++], ID_LEN, items[i].block_id);
    }
    free(items);
    return true;
}

bool Timeline_Save(Project *project, Timeline *timeline)
{
    if (timeline->ini_path[0] == '\0') {
        char relative[PATH_LEN];
        snprintf(relative, sizeof(relative), "timelines/%s.ini", timeline->id);
        Project_Path(project, relative, timeline->ini_path, sizeof(timeline->ini_path));
    }
    Ini ini;
    if (!Ini_LoadOrEmpty(&ini, timeline->ini_path)) return false;

    Ini_Set(&ini, "timeline", "name", timeline->name);
    // Renumber on every save so the file always reads 0001, 0002, ...
    Ini_ClearSection(&ini, "sequence");
    Ini_EnsureSection(&ini, "sequence");
    for (int i = 0; i < timeline->entry_count; i++) {
        char key[16];
        snprintf(key, sizeof(key), "%04d", i + 1);
        Ini_Set(&ini, "sequence", key, timeline->entries[i]);
    }
    const Ffmpeg_ExportSettings *settings = &timeline->export;
    Ini_SetInt64(&ini, "export", "width", settings->width);
    Ini_SetInt64(&ini, "export", "height", settings->height);
    Ini_Set(&ini, "export", "fps", settings->fps);
    Ini_Set(&ini, "export", "codec", settings->video_codec);
    Ini_SetInt64(&ini, "export", "crf", settings->crf);
    Ini_Set(&ini, "export", "preset", settings->preset);
    Ini_Set(&ini, "export", "audio_codec", settings->audio_codec);
    Ini_SetInt64(&ini, "export", "audio_bitrate", settings->audio_bitrate_k);
    Ini_SetInt64(&ini, "export", "sample_rate", settings->sample_rate);
    // Safety settings are written only when they differ from the default or are already there.
    if (settings->max_inputs != FFMPEG_DEFAULT_MAX_INPUTS || Ini_Get(&ini, "export", "max_inputs") != NULL) {
        Ini_SetInt64(&ini, "export", "max_inputs", settings->max_inputs);
    }
    if (settings->memory_limit_mb != 0 || Ini_Get(&ini, "export", "memory_limit_mb") != NULL) {
        Ini_SetInt64(&ini, "export", "memory_limit_mb", settings->memory_limit_mb);
    }

    bool ok = Ini_Save(&ini, timeline->ini_path);
    Ini_Free(&ini);
    return ok;
}

void Timeline_FreeEntries(Timeline *timeline)
{
    free(timeline->entries);
    timeline->entries     = NULL;
    timeline->entry_count = 0;
    timeline->entry_cap   = 0;
}
// < PERSISTENCE

// > TIMELINES
Timeline *Timeline_Find(Project *project, const char *id)
{
    for (int i = 0; i < project->timeline_count; i++) {
        if (strcmp(project->timelines[i].id, id) == 0) return &project->timelines[i];
    }
    return NULL;
}

bool Timeline_Create(Project *project, const char *id, const char *name)
{
    if (!Util_IsValidId(id)) {
        Error_Set("invalid timeline id '%s' (use letters, digits, '_', '-', '.')", id);
        return false;
    }
    char relative[PATH_LEN], ini_path[PATH_LEN];
    snprintf(relative, sizeof(relative), "timelines/%s.ini", id);
    Project_Path(project, relative, ini_path, sizeof(ini_path));
    if (Timeline_Find(project, id) != NULL || Util_FileExists(ini_path)) {
        Error_Set("timeline '%s' already exists", id);
        return false;
    }
    Timeline timeline = { 0 };
    Util_CopyString(timeline.id, sizeof(timeline.id), id);
    Util_CopyString(timeline.name, sizeof(timeline.name), name != NULL && name[0] != '\0' ? name : id);
    timeline.export = Ffmpeg_DefaultExportSettings();
    if (!Timeline_Save(project, &timeline)) return false;
    ARRAY_RESERVE_ONE(project->timelines, project->timeline_count, project->timeline_cap);
    project->timelines[project->timeline_count++] = timeline;
    return true;
}

bool Timeline_Delete(Project *project, const char *id)
{
    Timeline *timeline = Timeline_Find(project, id);
    if (timeline == NULL) {
        Error_Set("timeline '%s' not found", id);
        return false;
    }
    if (!Util_RemoveFile(timeline->ini_path)) return false;
    Timeline_FreeEntries(timeline);
    int index = (int)(timeline - project->timelines);
    memmove(&project->timelines[index], &project->timelines[index + 1],
        (size_t)(project->timeline_count - index - 1) * sizeof(Timeline));
    project->timeline_count--;
    return true;
}
// < TIMELINES

// > ENTRIES
static bool CheckIndex(const Timeline *timeline, int index)
{
    if (index < 0 || index >= timeline->entry_count) {
        Error_Set("position %d is out of range (timeline '%s' has %d entries)", index + 1, timeline->id, timeline->entry_count);
        return false;
    }
    return true;
}

bool Timeline_Insert(Project *project, Timeline *timeline, int index, const char *block_id)
{
    if (Block_Find(project, block_id) == NULL) {
        Error_Set("block '%s' not found", block_id);
        return false;
    }
    if (index < 0 || index > timeline->entry_count) {
        Error_Set("position %d is out of range (1..%d)", index + 1, timeline->entry_count + 1);
        return false;
    }
    ARRAY_RESERVE_ONE(timeline->entries, timeline->entry_count, timeline->entry_cap);
    memmove(&timeline->entries[index + 1], &timeline->entries[index], (size_t)(timeline->entry_count - index) * ID_LEN);
    Util_CopyString(timeline->entries[index], ID_LEN, block_id);
    timeline->entry_count++;
    return Timeline_Save(project, timeline);
}

bool Timeline_Append(Project *project, Timeline *timeline, const char *block_id)
{
    return Timeline_Insert(project, timeline, timeline->entry_count, block_id);
}

// Removes the reference only; the block definition stays in blocks/.
bool Timeline_Remove(Project *project, Timeline *timeline, int index)
{
    if (!CheckIndex(timeline, index)) return false;
    memmove(&timeline->entries[index], &timeline->entries[index + 1], (size_t)(timeline->entry_count - index - 1) * ID_LEN);
    timeline->entry_count--;
    return Timeline_Save(project, timeline);
}

bool Timeline_Move(Project *project, Timeline *timeline, int from, int to)
{
    if (!CheckIndex(timeline, from) || !CheckIndex(timeline, to)) return false;
    if (from == to) return true;
    char moving[ID_LEN];
    Util_CopyString(moving, sizeof(moving), timeline->entries[from]);
    if (from < to) memmove(&timeline->entries[from], &timeline->entries[from + 1], (size_t)(to - from) * ID_LEN);
    else           memmove(&timeline->entries[to + 1], &timeline->entries[to], (size_t)(from - to) * ID_LEN);
    Util_CopyString(timeline->entries[to], ID_LEN, moving);
    return Timeline_Save(project, timeline);
}

bool Timeline_DuplicateEntry(Project *project, Timeline *timeline, int index)
{
    if (!CheckIndex(timeline, index)) return false;
    char block_id[ID_LEN];
    Util_CopyString(block_id, sizeof(block_id), timeline->entries[index]);
    return Timeline_Insert(project, timeline, index + 1, block_id);
}

// Splits one entry at `offset_ms` (relative to the entry start).
// If the block is used only here it is cut in place, otherwise two new blocks are
// created, so other occurrences of the original block never change.
bool Timeline_SplitEntry(Project *project, Timeline *timeline, int index, int64_t offset_ms)
{
    if (!CheckIndex(timeline, index)) return false;
    Block *found = Block_Find(project, timeline->entries[index]);
    if (found == NULL) {
        Error_Set("block '%s' not found", timeline->entries[index]);
        return false;
    }
    Block block = *found;
    int64_t at_ms = block.start_ms + offset_ms;
    if (offset_ms <= 0 || offset_ms >= Block_Duration(&block)) {
        Error_Set("split offset %lld ms must be inside the entry (0..%lld ms)", (long long)offset_ms, (long long)Block_Duration(&block));
        return false;
    }

    char first[ID_LEN], second[ID_LEN];
    bool shared = Block_ReferenceCount(project, block.id) > 1;
    if (shared) {
        if (!Block_Split(project, block.id, at_ms, NULL, NULL, first, second)) return false;
    } else {
        char base[ID_LEN];
        snprintf(base, sizeof(base), "%.54s_b", block.id);
        if (!Block_UniqueId(project, base, second, sizeof(second))) return false;
        char tail_name[NAME_LEN];
        snprintf(tail_name, sizeof(tail_name), "%.120s (2)", block.name);
        if (!Block_Create(project, block.media_id, second, at_ms, block.end_ms, tail_name)) return false;
        if (!Block_Trim(project, block.id, block.start_ms, at_ms)) return false;
        Util_CopyString(first, sizeof(first), block.id);
    }
    Util_CopyString(timeline->entries[index], ID_LEN, first);
    return Timeline_Insert(project, timeline, index + 1, second);
}

// Trims one entry to a new source range. Shared blocks are forked first.
bool Timeline_TrimEntry(Project *project, Timeline *timeline, int index, int64_t start_ms, int64_t end_ms)
{
    if (!CheckIndex(timeline, index)) return false;
    Block *found = Block_Find(project, timeline->entries[index]);
    if (found == NULL) {
        Error_Set("block '%s' not found", timeline->entries[index]);
        return false;
    }
    Block block = *found;
    bool shared = Block_ReferenceCount(project, block.id) > 1;
    if (!shared) return Block_Trim(project, block.id, start_ms, end_ms);

    char base[ID_LEN], fork_id[ID_LEN];
    snprintf(base, sizeof(base), "%.54s_t", block.id);
    if (!Block_UniqueId(project, base, fork_id, sizeof(fork_id))) return false;
    if (!Block_Create(project, block.media_id, fork_id, start_ms, end_ms, block.name)) return false;
    Util_CopyString(timeline->entries[index], ID_LEN, fork_id);
    return Timeline_Save(project, timeline);
}
// < ENTRIES

// > TIME
// Unknown blocks count as zero length; validation reports them.
int64_t Timeline_EntryStart(Project *project, const Timeline *timeline, int index)
{
    int64_t start = 0;
    for (int i = 0; i < index && i < timeline->entry_count; i++) {
        Block *block = Block_Find(project, timeline->entries[i]);
        if (block != NULL && Block_Duration(block) > 0) start += Block_Duration(block);
    }
    return start;
}

int64_t Timeline_Duration(Project *project, const Timeline *timeline)
{
    return Timeline_EntryStart(project, timeline, timeline->entry_count);
}

bool Timeline_Resolve(Project *project, const Timeline *timeline, int64_t time_ms, Timeline_Position *out)
{
    *out = (Timeline_Position){ .entry = -1 };
    if (time_ms < 0) return false;
    int64_t start = 0;
    for (int i = 0; i < timeline->entry_count; i++) {
        Block *block = Block_Find(project, timeline->entries[i]);
        if (block == NULL || Block_Duration(block) <= 0) continue;
        int64_t duration = Block_Duration(block);
        if (time_ms < start + duration) {
            out->entry          = i;
            out->entry_start_ms = start;
            out->offset_ms      = time_ms - start;
            out->source_ms      = block->start_ms + out->offset_ms;
            out->block          = block;
            out->media          = Media_Find(project, block->media_id);
            return true;
        }
        start += duration;
    }
    return false;
}

// Turns the timeline into a flat list of source segments, checking every reference.
bool Timeline_BuildSegments(Project *project, const Timeline *timeline, Ffmpeg_Segment **out_segments, int *out_count)
{
    *out_segments = NULL;
    *out_count    = 0;
    Ffmpeg_Segment *segments = calloc((size_t)(timeline->entry_count > 0 ? timeline->entry_count : 1), sizeof(Ffmpeg_Segment));
    for (int i = 0; i < timeline->entry_count; i++) {
        Block *block = Block_Find(project, timeline->entries[i]);
        if (block == NULL) {
            Error_Set("timeline '%s' position %d: block '%s' not found", timeline->id, i + 1, timeline->entries[i]);
            free(segments);
            return false;
        }
        if (!Block_Check(project, block)) { free(segments); return false; }
        Media *media = Media_Find(project, block->media_id);
        if (media->missing) {
            Error_Set("media '%s' is missing: %s (use 'media relink')", media->id, media->path);
            free(segments);
            return false;
        }
        Ffmpeg_Segment *segment = &segments[i];
        Util_CopyString(segment->path, sizeof(segment->path), media->path);
        segment->start_ms  = block->start_ms;
        segment->end_ms    = block->end_ms;
        segment->has_video = media->has_video;
        segment->has_audio = media->has_audio;
    }
    *out_segments = segments;
    *out_count    = timeline->entry_count;
    return true;
}
// < TIME

// > REPLACE
int Timeline_ReplaceBlock(Project *project, const char *old_id, const char *new_id)
{
    if (Block_Find(project, new_id) == NULL) { Error_Set("block '%s' not found", new_id); return -1; }
    if (strcmp(old_id, new_id) == 0) return 0;
    int changed = 0;
    for (int t = 0; t < project->timeline_count; t++) {
        Timeline *timeline = &project->timelines[t];
        int in_timeline = 0;
        for (int i = 0; i < timeline->entry_count; i++) {
            if (strcmp(timeline->entries[i], old_id) != 0) continue;
            Util_CopyString(timeline->entries[i], ID_LEN, new_id);
            in_timeline++;
        }
        if (in_timeline > 0 && !Timeline_Save(project, timeline)) return -1;
        changed += in_timeline;
    }
    return changed;
}
// < REPLACE
