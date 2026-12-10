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

static Timeline_Track MakeTrack(const char *id, const char *name)
{
    Timeline_Track track = { .volume = 1.0f };
    Util_CopyString(track.id, sizeof(track.id), id);
    Util_CopyString(track.name, sizeof(track.name), name != NULL && name[0] != '\0' ? name : id);
    return track;
}

static int CompareClips(const void *a, const void *b)
{
    const Timeline_Clip *left = a, *right = b;
    if (left->start_ms != right->start_ms) return left->start_ms < right->start_ms ? -1 : 1;
    return 0;
}

static bool IsNumberKey(const char *key)
{
    char *end = NULL;
    strtol(key, &end, 10);
    return end != key && *end == '\0';
}

// `BLOCK@START_MS` then optional `fade_in=MS fade_out=MS gain=X`, separated by spaces. Any other
// option makes the file unreadable rather than being dropped on the next save.
static bool ParseClip(const char *value, Timeline_Clip *clip)
{
    *clip = (Timeline_Clip){ .gain = 1.0f };
    char text[ID_LEN + 256];
    if (strlen(value) >= sizeof(text)) { Error_Set("clip value is too long"); return false; }
    Util_CopyString(text, sizeof(text), value);
    char *save = NULL;
    char *head = strtok_r(text, " \t", &save);
    char *at   = head != NULL ? strrchr(head, '@') : NULL;
    char *end  = NULL;
    long long start = at != NULL ? strtoll(at + 1, &end, 10) : -1;
    if (at == NULL || end == at + 1 || *end != '\0' || start < 0 || at == head || (size_t)(at - head) >= ID_LEN) {
        Error_Set("must be BLOCK@START_MS [fade_in=MS] [fade_out=MS] [gain=X]");
        return false;
    }
    *at = '\0';
    Util_CopyString(clip->block, sizeof(clip->block), head);
    clip->start_ms = start;
    for (char *option = strtok_r(NULL, " \t", &save); option != NULL; option = strtok_r(NULL, " \t", &save)) {
        char *equals = strchr(option, '=');
        if (equals == NULL) { Error_Set("clip option '%s' must be NAME=VALUE", option); return false; }
        *equals = '\0';
        const char *name = option, *number = equals + 1;
        end = NULL;
        if (strcmp(name, "gain") == 0) {
            double gain = strtod(number, &end);
            if (end == number || *end != '\0' || gain < 0 || gain > TIMELINE_MAX_CLIP_GAIN) {
                Error_Set("clip gain '%s' must be 0..%g", number, (double)TIMELINE_MAX_CLIP_GAIN);
                return false;
            }
            clip->gain = (float)gain;
            continue;
        }
        long long ms = strtoll(number, &end, 10);
        if (end == number || *end != '\0' || ms < 0) { Error_Set("clip %s '%s' must be milliseconds >= 0", name, number); return false; }
        if (strcmp(name, "fade_in") == 0)       clip->fade_in_ms = ms;
        else if (strcmp(name, "fade_out") == 0) clip->fade_out_ms = ms;
        else { Error_Set("unknown clip option '%s' (fade_in, fade_out, gain)", name); return false; }
    }
    return true;
}

static void FormatClip(const Timeline_Clip *clip, char *out, size_t size)
{
    size_t used = (size_t)snprintf(out, size, "%s@%lld", clip->block, (long long)clip->start_ms);
    if (clip->fade_in_ms > 0 && used < size)  used += (size_t)snprintf(out + used, size - used, " fade_in=%lld", (long long)clip->fade_in_ms);
    if (clip->fade_out_ms > 0 && used < size) used += (size_t)snprintf(out + used, size - used, " fade_out=%lld", (long long)clip->fade_out_ms);
    if (clip->gain != 1.0f && used < size)    snprintf(out + used, size - used, " gain=%.4g", (double)clip->gain);
}

// [timeline] tracks=a,main,b gives the priority order; a [track.<id>] section not listed there
// is kept (added below the listed ones) so no data is dropped. Clips are `NNNN=block@start_ms`.
static bool LoadTracks(const Ini *ini, const char *ini_path, Timeline *timeline)
{
    char order[TIMELINE_MAX_TRACKS * ID_LEN];
    Util_CopyString(order, sizeof(order), Ini_GetOr(ini, "timeline", "tracks", ""));
    for (char *item = strtok(order, ","); item != NULL; item = strtok(NULL, ",")) {
        char *id = Util_Trim(item);
        if (id[0] == '\0' || Timeline_FindTrack(timeline, id) >= 0) continue;
        if (!Util_IsValidId(id)) { Error_Set("%s: invalid track id '%s' in [timeline] tracks", ini_path, id); return false; }
        if (timeline->track_count >= TIMELINE_MAX_TRACKS) { Error_Set("%s: more than %d tracks", ini_path, TIMELINE_MAX_TRACKS); return false; }
        timeline->tracks[timeline->track_count++] = MakeTrack(id, NULL);
    }
    for (int i = 0; i < ini->count; i++) {
        const Ini_Line *line = &ini->lines[i];
        if (line->type != EIni_Line_Section || strncmp(line->text, "track.", 6) != 0) continue;
        const char *id = line->text + 6;
        if (Timeline_FindTrack(timeline, id) >= 0) continue;
        if (!Util_IsValidId(id)) { Error_Set("%s: invalid track section [%s]", ini_path, line->text); return false; }
        if (timeline->track_count >= TIMELINE_MAX_TRACKS) { Error_Set("%s: more than %d tracks", ini_path, TIMELINE_MAX_TRACKS); return false; }
        timeline->tracks[timeline->track_count++] = MakeTrack(id, NULL);
    }
    if (Timeline_FindTrack(timeline, TIMELINE_MAIN_TRACK) < 0) {
        if (timeline->track_count >= TIMELINE_MAX_TRACKS) { Error_Set("%s: more than %d tracks", ini_path, TIMELINE_MAX_TRACKS); return false; }
        timeline->tracks[timeline->track_count++] = MakeTrack(TIMELINE_MAIN_TRACK, "Main");
    }

    for (int t = 0; t < timeline->track_count; t++) {
        Timeline_Track *track = &timeline->tracks[t];
        char section[ID_LEN + 8];
        snprintf(section, sizeof(section), "track.%s", track->id);
        Util_CopyString(track->name, sizeof(track->name), Ini_GetOr(ini, section, "name", strcmp(track->id, TIMELINE_MAIN_TRACK) == 0 ? "Main" : track->id));
        const char *volume = Ini_Get(ini, section, "volume");
        if (volume != NULL) track->volume = (float)atof(volume);
        if (track->volume < 0 || track->volume > TIMELINE_MAX_VOLUME) track->volume = 1.0f;
        const char *muted = Ini_Get(ini, section, "muted");
        track->muted = muted != NULL && (strcmp(muted, "true") == 0 || strcmp(muted, "1") == 0);
        for (int i = 0; i < ini->count; i++) {
            const Ini_Line *line = &ini->lines[i];
            if (line->type != EIni_Line_Pair || strcmp(line->section, section) != 0 || !IsNumberKey(line->key)) continue;
            if (strcmp(track->id, TIMELINE_MAIN_TRACK) == 0) {
                Error_Set("%s: the main track's clips are in [sequence], not [%s]", ini_path, section);
                return false;
            }
            Timeline_Clip clip;
            if (!ParseClip(line->value, &clip)) {
                Error_Set("%s: [%s] %s=%s: %s", ini_path, section, line->key, line->value, Error_Get());
                return false;
            }
            ARRAY_RESERVE_ONE(track->clips, track->clip_count, track->clip_cap);
            track->clips[track->clip_count++] = clip;
        }
        if (track->clip_count > 1) qsort(track->clips, (size_t)track->clip_count, sizeof(Timeline_Clip), CompareClips);
    }
    return true;
}

static void SaveTracks(Ini *ini, const Timeline *timeline)
{
    // A timeline with only "main" and no track settings keeps its old, simpler format.
    bool layered = timeline->track_count > 1 || Ini_Get(ini, "timeline", "tracks") != NULL;
    if (layered) {
        char order[TIMELINE_MAX_TRACKS * ID_LEN] = "";
        for (int t = 0; t < timeline->track_count; t++) {
            if (t > 0) strncat(order, ",", sizeof(order) - strlen(order) - 1);
            strncat(order, timeline->tracks[t].id, sizeof(order) - strlen(order) - 1);
        }
        Ini_Set(ini, "timeline", "tracks", order);
    }
    for (int t = 0; t < timeline->track_count; t++) {
        const Timeline_Track *track = &timeline->tracks[t];
        bool main = strcmp(track->id, TIMELINE_MAIN_TRACK) == 0;
        char section[ID_LEN + 8];
        snprintf(section, sizeof(section), "track.%s", track->id);
        bool settings = !main || track->muted || track->volume != 1.0f || strcmp(track->name, "Main") != 0 || Ini_HasSection(ini, section);
        if (!settings) continue;
        Ini_Set(ini, section, "name", track->name);
        char volume[32];
        snprintf(volume, sizeof(volume), "%.4f", (double)track->volume);
        Ini_Set(ini, section, "volume", volume);
        Ini_Set(ini, section, "muted", track->muted ? "true" : "false");
        // Clip keys are renumbered on every save; other keys and comments stay.
        for (int i = ini->count - 1; i >= 0; i--) {
            const Ini_Line *line = &ini->lines[i];
            if (line->type == EIni_Line_Pair && strcmp(line->section, section) == 0 && IsNumberKey(line->key)) {
                char key[64];
                Util_CopyString(key, sizeof(key), line->key);
                Ini_Remove(ini, section, key);
            }
        }
        for (int c = 0; c < track->clip_count; c++) {
            char key[16], value[ID_LEN + 128];
            snprintf(key, sizeof(key), "%04d", c + 1);
            FormatClip(&track->clips[c], value, sizeof(value));
            Ini_Set(ini, section, key, value);
        }
    }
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
    if (!ok) {
        Ini_Free(&ini);
        free(items);
        return false;
    }
    if (count > 1) qsort(items, (size_t)count, sizeof(SequenceItem), CompareSequence);
    for (int i = 0; i < count; i++) {
        ARRAY_RESERVE_ONE(timeline->entries, timeline->entry_count, timeline->entry_cap);
        Util_CopyString(timeline->entries[timeline->entry_count++], ID_LEN, items[i].block_id);
    }
    free(items);

    // Tracks (main + layered tracks), from the same file.
    ok = LoadTracks(&ini, ini_path, timeline);
    Ini_Free(&ini);
    if (!ok) Timeline_FreeEntries(timeline);
    return ok;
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
    if (timeline->track_count == 0) {
        timeline->tracks[0] = MakeTrack(TIMELINE_MAIN_TRACK, "Main");
        timeline->track_count = 1;
    }
    SaveTracks(&ini, timeline);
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
    for (int t = 0; t < timeline->track_count; t++) {
        free(timeline->tracks[t].clips);
        timeline->tracks[t].clips      = NULL;
        timeline->tracks[t].clip_count = 0;
        timeline->tracks[t].clip_cap   = 0;
    }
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
    timeline.tracks[0] = MakeTrack(TIMELINE_MAIN_TRACK, "Main");
    timeline.track_count = 1;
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
        if (!Block_CopyTags(project, block.id, second)) return false;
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
    if (!Block_CopyTags(project, block.id, fork_id)) return false;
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

int64_t Timeline_SequenceDuration(Project *project, const Timeline *timeline)
{
    return Timeline_EntryStart(project, timeline, timeline->entry_count);
}

int64_t Timeline_Duration(Project *project, const Timeline *timeline)
{
    int64_t total = Timeline_SequenceDuration(project, timeline);
    for (int t = 0; t < timeline->track_count; t++) {
        const Timeline_Track *track = &timeline->tracks[t];
        for (int c = 0; c < track->clip_count; c++) {
            int64_t end = Timeline_ClipEnd(project, &track->clips[c]);
            if (end > total) total = end;
        }
    }
    return total;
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
        segment->channels  = media->channels;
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
        for (int tr = 0; tr < timeline->track_count; tr++) {
            Timeline_Track *track = &timeline->tracks[tr];
            for (int c = 0; c < track->clip_count; c++) {
                if (strcmp(track->clips[c].block, old_id) != 0) continue;
                Util_CopyString(track->clips[c].block, ID_LEN, new_id);
                in_timeline++;
            }
        }
        if (in_timeline > 0 && !Timeline_Save(project, timeline)) return -1;
        changed += in_timeline;
    }
    return changed;
}
// < REPLACE

// > TRACKS
int Timeline_FindTrack(const Timeline *timeline, const char *track_id)
{
    for (int t = 0; t < timeline->track_count; t++) {
        if (strcmp(timeline->tracks[t].id, track_id) == 0) return t;
    }
    return -1;
}

int Timeline_MainTrack(const Timeline *timeline)
{
    return Timeline_FindTrack(timeline, TIMELINE_MAIN_TRACK);
}

static Timeline_Track *TrackOrError(Timeline *timeline, const char *track_id)
{
    int index = Timeline_FindTrack(timeline, track_id);
    if (index < 0) { Error_Set("timeline '%s' has no track '%s'", timeline->id, track_id); return NULL; }
    return &timeline->tracks[index];
}

bool Timeline_AddTrack(Project *project, Timeline *timeline, const char *wanted_id, const char *name)
{
    if (timeline->track_count >= TIMELINE_MAX_TRACKS) { Error_Set("a timeline has at most %d tracks", TIMELINE_MAX_TRACKS); return false; }
    char id[ID_LEN];
    if (wanted_id != NULL && wanted_id[0] != '\0') {
        if (!Util_IsValidId(wanted_id)) { Error_Set("invalid track id '%s' (use letters, digits, '_', '-', '.')", wanted_id); return false; }
        if (Timeline_FindTrack(timeline, wanted_id) >= 0) { Error_Set("track '%s' already exists", wanted_id); return false; }
        Util_CopyString(id, sizeof(id), wanted_id);
    } else {
        for (int n = 1; ; n++) {
            snprintf(id, sizeof(id), "track%02d", n);
            if (Timeline_FindTrack(timeline, id) < 0) break;
        }
    }
    memmove(&timeline->tracks[1], &timeline->tracks[0], (size_t)timeline->track_count * sizeof(Timeline_Track));
    timeline->tracks[0] = MakeTrack(id, name);
    timeline->track_count++;
    return Timeline_Save(project, timeline);
}

bool Timeline_RemoveTrack(Project *project, Timeline *timeline, const char *track_id, bool force)
{
    Timeline_Track *track = TrackOrError(timeline, track_id);
    if (track == NULL) return false;
    if (strcmp(track_id, TIMELINE_MAIN_TRACK) == 0) { Error_Set("the main track cannot be removed"); return false; }
    if (track->clip_count > 0 && !force) {
        Error_Set("track '%s' has %d clip(s); remove them first (or use --force)", track_id, track->clip_count);
        return false;
    }
    char section[ID_LEN + 8];
    snprintf(section, sizeof(section), "track.%s", track_id);
    free(track->clips);
    int index = (int)(track - timeline->tracks);
    memmove(&timeline->tracks[index], &timeline->tracks[index + 1], (size_t)(timeline->track_count - index - 1) * sizeof(Timeline_Track));
    timeline->track_count--;
    if (!Timeline_Save(project, timeline)) return false;
    // The removed track's section goes too (Save only writes the tracks that exist).
    Ini ini;
    if (!Ini_LoadOrEmpty(&ini, timeline->ini_path)) return false;
    Ini_RemoveSection(&ini, section);
    bool ok = Ini_Save(&ini, timeline->ini_path);
    Ini_Free(&ini);
    return ok;
}

bool Timeline_MoveTrack(Project *project, Timeline *timeline, const char *track_id, int position)
{
    Timeline_Track *track = TrackOrError(timeline, track_id);
    if (track == NULL) return false;
    if (position < 0 || position >= timeline->track_count) {
        Error_Set("track position %d is out of range (1..%d)", position + 1, timeline->track_count);
        return false;
    }
    int from = (int)(track - timeline->tracks);
    if (from == position) return true;
    Timeline_Track moving = *track;
    if (from < position) memmove(&timeline->tracks[from], &timeline->tracks[from + 1], (size_t)(position - from) * sizeof(Timeline_Track));
    else                 memmove(&timeline->tracks[position + 1], &timeline->tracks[position], (size_t)(from - position) * sizeof(Timeline_Track));
    timeline->tracks[position] = moving;
    return Timeline_Save(project, timeline);
}

bool Timeline_SetTrack(Project *project, Timeline *timeline, const char *track_id, const char *name, float volume, bool muted)
{
    Timeline_Track *track = TrackOrError(timeline, track_id);
    if (track == NULL) return false;
    if (volume < 0 || volume > TIMELINE_MAX_VOLUME) { Error_Set("track volume must be 0..2"); return false; }
    if (name != NULL && name[0] != '\0') Util_CopyString(track->name, sizeof(track->name), name);
    track->volume = volume;
    track->muted  = muted;
    return Timeline_Save(project, timeline);
}

int64_t Timeline_ClipEnd(Project *project, const Timeline_Clip *clip)
{
    Block *block = Block_Find(project, clip->block);
    return clip->start_ms + (block != NULL && Block_Duration(block) > 0 ? Block_Duration(block) : 0);
}

// The clip [start, start + length) must not overlap another clip of the track (`skip` excepted).
static bool ClipFits(Project *project, const Timeline_Track *track, int skip, int64_t start_ms, int64_t length_ms)
{
    for (int c = 0; c < track->clip_count; c++) {
        if (c == skip) continue;
        int64_t other_start = track->clips[c].start_ms, other_end = Timeline_ClipEnd(project, &track->clips[c]);
        if (start_ms < other_end && other_start < start_ms + length_ms) {
            Error_Set("the clip would overlap '%s' (%lld..%lld ms) on track '%s'", track->clips[c].block,
                      (long long)other_start, (long long)other_end, track->id);
            return false;
        }
    }
    return true;
}

bool Timeline_ClipFitsAt(Project *project, const Timeline *timeline, int track, int skip, int64_t start_ms, int64_t length_ms)
{
    if (track < 0 || track >= timeline->track_count) { Error_Set("no such track"); return false; }
    if (strcmp(timeline->tracks[track].id, TIMELINE_MAIN_TRACK) == 0) { Error_Set("the main track is a sequence: clips cannot be placed on it"); return false; }
    if (start_ms < 0) { Error_Set("clip start must be >= 0"); return false; }
    return ClipFits(project, &timeline->tracks[track], skip, start_ms, length_ms);
}

static int SortTrack(Timeline_Track *track, int keep_index)
{
    Timeline_Clip kept = track->clips[keep_index];
    qsort(track->clips, (size_t)track->clip_count, sizeof(Timeline_Clip), CompareClips);
    for (int c = 0; c < track->clip_count; c++) {
        if (track->clips[c].start_ms == kept.start_ms && strcmp(track->clips[c].block, kept.block) == 0) return c;
    }
    return keep_index;
}

int Timeline_AddClip(Project *project, Timeline *timeline, const char *track_id, const char *block_id, int64_t start_ms)
{
    Timeline_Track *track = TrackOrError(timeline, track_id);
    if (track == NULL) return -1;
    if (strcmp(track_id, TIMELINE_MAIN_TRACK) == 0) { Error_Set("the main track is a sequence: use 'timeline append'"); return -1; }
    Block *block = Block_Find(project, block_id);
    if (block == NULL) { Error_Set("block '%s' not found", block_id); return -1; }
    if (start_ms < 0) { Error_Set("clip start must be >= 0"); return -1; }
    if (!ClipFits(project, track, -1, start_ms, Block_Duration(block))) return -1;
    ARRAY_RESERVE_ONE(track->clips, track->clip_count, track->clip_cap);
    Timeline_Clip *clip = &track->clips[track->clip_count++];
    *clip = (Timeline_Clip){ .start_ms = start_ms, .gain = 1.0f };
    Util_CopyString(clip->block, sizeof(clip->block), block_id);
    int index = SortTrack(track, track->clip_count - 1);
    return Timeline_Save(project, timeline) ? index : -1;
}

static bool CheckClip(const Timeline_Track *track, int index)
{
    if (index < 0 || index >= track->clip_count) {
        Error_Set("clip %d is out of range (track '%s' has %d clips)", index + 1, track->id, track->clip_count);
        return false;
    }
    return true;
}

bool Timeline_MoveClip(Project *project, Timeline *timeline, const char *track_id, int index, int64_t start_ms)
{
    Timeline_Track *track = TrackOrError(timeline, track_id);
    if (track == NULL || !CheckClip(track, index)) return false;
    if (start_ms < 0) { Error_Set("clip start must be >= 0"); return false; }
    Timeline_Clip *clip = &track->clips[index];
    if (!ClipFits(project, track, index, start_ms, Timeline_ClipEnd(project, clip) - clip->start_ms)) return false;
    clip->start_ms = start_ms;
    SortTrack(track, index);
    return Timeline_Save(project, timeline);
}

int Timeline_MoveClipToTrack(Project *project, Timeline *timeline, const char *from_id, int index, const char *to_id, int64_t start_ms)
{
    Timeline_Track *from = TrackOrError(timeline, from_id);
    if (from == NULL || !CheckClip(from, index)) return -1;
    if (strcmp(from_id, to_id) == 0) {
        if (!Timeline_MoveClip(project, timeline, from_id, index, start_ms)) return -1;
        return Timeline_TrackClipAt(project, timeline, Timeline_FindTrack(timeline, from_id), start_ms);
    }
    int to_index = Timeline_FindTrack(timeline, to_id);
    Timeline_Clip moving = from->clips[index];
    int64_t length = Timeline_ClipEnd(project, &moving) - moving.start_ms;
    if (to_index < 0) { Error_Set("timeline '%s' has no track '%s'", timeline->id, to_id); return -1; }
    if (!Timeline_ClipFitsAt(project, timeline, to_index, -1, start_ms, length)) return -1;
    // Removed from its track, then placed on the other one with its fades and gain: one save.
    memmove(&from->clips[index], &from->clips[index + 1], (size_t)(from->clip_count - index - 1) * sizeof(Timeline_Clip));
    from->clip_count--;
    Timeline_Track *to = &timeline->tracks[to_index];
    ARRAY_RESERVE_ONE(to->clips, to->clip_count, to->clip_cap);
    moving.start_ms = start_ms;
    to->clips[to->clip_count++] = moving;
    int placed = SortTrack(to, to->clip_count - 1);
    return Timeline_Save(project, timeline) ? placed : -1;
}

bool Timeline_RemoveClip(Project *project, Timeline *timeline, const char *track_id, int index)
{
    Timeline_Track *track = TrackOrError(timeline, track_id);
    if (track == NULL || !CheckClip(track, index)) return false;
    memmove(&track->clips[index], &track->clips[index + 1], (size_t)(track->clip_count - index - 1) * sizeof(Timeline_Clip));
    track->clip_count--;
    return Timeline_Save(project, timeline);
}

// > CLIP EDITS
static bool CheckEnvelope(int64_t length_ms, int64_t fade_in_ms, int64_t fade_out_ms, float gain)
{
    if (fade_in_ms < 0 || fade_out_ms < 0) { Error_Set("fades must be >= 0 ms"); return false; }
    if (fade_in_ms + fade_out_ms > length_ms) {
        Error_Set("fade in %lld ms + fade out %lld ms are longer than the clip (%lld ms)",
                  (long long)fade_in_ms, (long long)fade_out_ms, (long long)length_ms);
        return false;
    }
    if (!(gain >= 0 && gain <= TIMELINE_MAX_CLIP_GAIN)) { Error_Set("clip gain must be 0..%g", (double)TIMELINE_MAX_CLIP_GAIN); return false; }
    return true;
}

bool Timeline_SetClipEnvelope(Project *project, Timeline *timeline, const char *track_id, int index,
                              int64_t fade_in_ms, int64_t fade_out_ms, float gain)
{
    Timeline_Track *track = TrackOrError(timeline, track_id);
    if (track == NULL || !CheckClip(track, index)) return false;
    Timeline_Clip *clip = &track->clips[index];
    if (!CheckEnvelope(Timeline_ClipEnd(project, clip) - clip->start_ms, fade_in_ms, fade_out_ms, gain)) return false;
    clip->fade_in_ms  = fade_in_ms;
    clip->fade_out_ms = fade_out_ms;
    clip->gain        = gain;
    return Timeline_Save(project, timeline);
}

// Fades never longer than the clip: the fade out shrinks first, then the fade in.
static void FitFades(Timeline_Clip *clip, int64_t length_ms)
{
    if (clip->fade_in_ms > length_ms) clip->fade_in_ms = length_ms;
    if (clip->fade_in_ms + clip->fade_out_ms > length_ms) clip->fade_out_ms = length_ms - clip->fade_in_ms;
}

bool Timeline_TrimClip(Project *project, Timeline *timeline, const char *track_id, int index,
                       int64_t source_start_ms, int64_t source_end_ms)
{
    Timeline_Track *track = TrackOrError(timeline, track_id);
    if (track == NULL || !CheckClip(track, index)) return false;
    Block *found = Block_Find(project, track->clips[index].block);
    if (found == NULL) { Error_Set("block '%s' not found", track->clips[index].block); return false; }
    Block block = *found;
    if (source_start_ms == block.start_ms && source_end_ms == block.end_ms) return true;
    Media *media = Media_Find(project, block.media_id);
    int64_t media_ms = media != NULL ? media->duration_ms : 0;
    if (source_start_ms < 0 || source_end_ms <= source_start_ms || (media_ms > 0 && source_end_ms > media_ms)) {
        Error_Set("trim range %lld..%lld ms is outside the media (0..%lld ms)", (long long)source_start_ms,
                  (long long)source_end_ms, (long long)media_ms);
        return false;
    }
    Timeline_Clip clip = track->clips[index];
    clip.start_ms += source_start_ms - block.start_ms;
    if (clip.start_ms < 0) { Error_Set("the clip would start before 0 (move it right first)"); return false; }
    if (!ClipFits(project, track, index, clip.start_ms, source_end_ms - source_start_ms)) return false;
    FitFades(&clip, source_end_ms - source_start_ms);

    if (Block_ReferenceCount(project, block.id) > 1) {
        char base[ID_LEN];
        snprintf(base, sizeof(base), "%.54s_t", block.id);
        if (!Block_UniqueId(project, base, clip.block, sizeof(clip.block))) return false;
        if (!Block_Create(project, block.media_id, clip.block, source_start_ms, source_end_ms, block.name)) return false;
        if (!Block_CopyTags(project, block.id, clip.block)) return false;
    } else if (!Block_Trim(project, block.id, source_start_ms, source_end_ms)) {
        return false;
    }
    track->clips[index] = clip;
    SortTrack(track, index);
    return Timeline_Save(project, timeline);
}

bool Timeline_SplitClip(Project *project, Timeline *timeline, const char *track_id, int index, int64_t offset_ms)
{
    Timeline_Track *track = TrackOrError(timeline, track_id);
    if (track == NULL || !CheckClip(track, index)) return false;
    Block *found = Block_Find(project, track->clips[index].block);
    if (found == NULL) { Error_Set("block '%s' not found", track->clips[index].block); return false; }
    Block block = *found;
    int64_t at_ms = block.start_ms + offset_ms;
    if (offset_ms <= 0 || offset_ms >= Block_Duration(&block)) {
        Error_Set("split offset %lld ms must be inside the clip (0..%lld ms)", (long long)offset_ms, (long long)Block_Duration(&block));
        return false;
    }

    char first[ID_LEN], second[ID_LEN];
    if (Block_ReferenceCount(project, block.id) > 1) {
        if (!Block_Split(project, block.id, at_ms, NULL, NULL, first, second)) return false;
    } else {
        char base[ID_LEN];
        snprintf(base, sizeof(base), "%.54s_b", block.id);
        if (!Block_UniqueId(project, base, second, sizeof(second))) return false;
        char tail_name[NAME_LEN];
        snprintf(tail_name, sizeof(tail_name), "%.120s (2)", block.name);
        if (!Block_Create(project, block.media_id, second, at_ms, block.end_ms, tail_name)) return false;
        if (!Block_CopyTags(project, block.id, second)) return false;
        if (!Block_Trim(project, block.id, block.start_ms, at_ms)) return false;
        Util_CopyString(first, sizeof(first), block.id);
    }
    Timeline_Clip head = track->clips[index], tail = head;
    Util_CopyString(head.block, sizeof(head.block), first);
    head.fade_out_ms = 0;
    FitFades(&head, offset_ms);
    Util_CopyString(tail.block, sizeof(tail.block), second);
    tail.start_ms   += offset_ms;
    tail.fade_in_ms  = 0;
    FitFades(&tail, Block_Duration(&block) - offset_ms);
    track->clips[index] = head;
    ARRAY_RESERVE_ONE(track->clips, track->clip_count, track->clip_cap);
    memmove(&track->clips[index + 2], &track->clips[index + 1], (size_t)(track->clip_count - index - 1) * sizeof(Timeline_Clip));
    track->clips[index + 1] = tail;
    track->clip_count++;
    return Timeline_Save(project, timeline);
}
// < CLIP EDITS

int Timeline_TrackClipAt(Project *project, const Timeline *timeline, int track, int64_t time_ms)
{
    if (track < 0 || track >= timeline->track_count) return -1;
    const Timeline_Track *t = &timeline->tracks[track];
    if (strcmp(t->id, TIMELINE_MAIN_TRACK) == 0) {
        Timeline_Position position;
        return Timeline_Resolve(project, timeline, time_ms, &position) ? position.entry : -1;
    }
    for (int c = 0; c < t->clip_count; c++) {
        if (time_ms >= t->clips[c].start_ms && time_ms < Timeline_ClipEnd(project, &t->clips[c])) return c;
    }
    return -1;
}

typedef struct {
    Ffmpeg_Segment  *items;
    int             count;
    int             cap;
} SegmentList;

static void PushGap(SegmentList *list, int64_t length_ms)
{
    if (length_ms <= 0) return;
    ARRAY_RESERVE_ONE(list->items, list->count, list->cap);
    list->items[list->count++] = (Ffmpeg_Segment){ .start_ms = 0, .end_ms = length_ms };
}

static bool PushBlock(Project *project, SegmentList *list, const char *block_id, const Timeline_Clip *clip, bool strict, const char *where)
{
    Block *block = Block_Find(project, block_id);
    if (block == NULL || Block_Duration(block) <= 0) {
        if (strict) { Error_Set("%s: block '%s' not found", where, block_id); return false; }
        return true;
    }
    if (strict && !Block_Check(project, block)) return false;
    Media *media = Media_Find(project, block->media_id);
    bool usable = media != NULL && !media->missing;
    if (strict && !usable) {
        Error_Set("media '%s' is missing (use 'media relink')", block->media_id);
        return false;
    }
    ARRAY_RESERVE_ONE(list->items, list->count, list->cap);
    Ffmpeg_Segment *segment = &list->items[list->count++];
    *segment = (Ffmpeg_Segment){ .start_ms = block->start_ms, .end_ms = block->end_ms };
    if (usable) {
        Util_CopyString(segment->path, sizeof(segment->path), media->path);
        segment->has_video = media->has_video;
        segment->has_audio = media->has_audio;
        segment->channels  = media->channels;
    }
    if (clip != NULL) {
        segment->envelope    = true;
        segment->fade_in_ms  = clip->fade_in_ms;
        segment->fade_out_ms = clip->fade_out_ms;
        segment->gain        = clip->gain;
    }
    return true;
}

bool Timeline_TrackSegments(Project *project, const Timeline *timeline, int track, int64_t total_ms, bool strict,
                            Ffmpeg_Segment **out_segments, int *out_count)
{
    *out_segments = NULL;
    *out_count    = 0;
    if (track < 0 || track >= timeline->track_count) { Error_Set("no track %d", track + 1); return false; }
    const Timeline_Track *t = &timeline->tracks[track];
    SegmentList list = { 0 };
    int64_t at = 0;
    char where[ID_LEN * 2 + 32];
    if (strcmp(t->id, TIMELINE_MAIN_TRACK) == 0) {
        for (int i = 0; i < timeline->entry_count; i++) {
            snprintf(where, sizeof(where), "timeline '%s' position %d", timeline->id, i + 1);
            int before = list.count;
            if (!PushBlock(project, &list, timeline->entries[i], NULL, strict, where)) { free(list.items); return false; }
            if (list.count > before) at += list.items[list.count - 1].end_ms - list.items[list.count - 1].start_ms;
        }
    } else {
        for (int c = 0; c < t->clip_count; c++) {
            snprintf(where, sizeof(where), "timeline '%s' track '%s' clip %d", timeline->id, t->id, c + 1);
            if (t->clips[c].start_ms < at) continue;          // Overlap written by hand: the earlier clip wins
            PushGap(&list, t->clips[c].start_ms - at);
            int before = list.count;
            if (!PushBlock(project, &list, t->clips[c].block, &t->clips[c], strict, where)) { free(list.items); return false; }
            at = t->clips[c].start_ms;
            if (list.count > before) at += list.items[list.count - 1].end_ms - list.items[list.count - 1].start_ms;
        }
    }
    PushGap(&list, total_ms - at);
    *out_segments = list.items;
    *out_count    = list.count;
    return true;
}

bool Timeline_PrepareExport(Project *project, const Timeline *timeline, Ffmpeg_Export *job)
{
    bool only_main = timeline->track_count <= 1;
    for (int t = 0; t < timeline->track_count && only_main; t++) {
        if (timeline->tracks[t].muted || timeline->tracks[t].volume != 1.0f) only_main = false;
    }
    if (only_main) return Timeline_BuildSegments(project, timeline, &job->segments, &job->segment_count);

    int64_t total = Timeline_Duration(project, timeline);
    if (total <= 0) { Error_Set("timeline '%s' is empty", timeline->id); return false; }
    job->layers = calloc((size_t)timeline->track_count, sizeof(Ffmpeg_Layer));
    job->layer_count = 0;
    for (int t = timeline->track_count - 1; t >= 0; t--) {      // Bottom (last) first
        Ffmpeg_Layer *layer = &job->layers[job->layer_count];
        if (!Timeline_TrackSegments(project, timeline, t, total, true, &layer->segments, &layer->count)) return false;
        layer->volume = timeline->tracks[t].volume;
        layer->muted  = timeline->tracks[t].muted;
        job->layer_count++;
    }
    job->total_ms = total;
    return true;
}
static bool BlockHasPicture(Project *project, const char *block_id)
{
    Block *block = Block_Find(project, block_id);
    Media *media = block != NULL ? Media_Find(project, block->media_id) : NULL;
    return media != NULL && media->has_video;
}

bool Timeline_HasPicture(Project *project, const Timeline *timeline)
{
    for (int i = 0; i < timeline->entry_count; i++) if (BlockHasPicture(project, timeline->entries[i])) return true;
    for (int t = 0; t < timeline->track_count; t++) {
        for (int c = 0; c < timeline->tracks[t].clip_count; c++) {
            if (BlockHasPicture(project, timeline->tracks[t].clips[c].block)) return true;
        }
    }
    return false;
}

void Timeline_DefaultExportPath(Project *project, const Timeline *timeline, char *out, size_t size)
{
    char relative[PATH_LEN];
    snprintf(relative, sizeof(relative), "export/%s.%s", timeline->id, Timeline_HasPicture(project, timeline) ? "mp4" : "mp3");
    Project_Path(project, relative, out, size);
}
// < TRACKS
