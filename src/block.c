#include "block.h"
#include "ini.h"
#include "project.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// > PERSISTENCE
bool Block_LoadFile(const char *ini_path, Block *block)
{
    Ini ini;
    if (!Ini_Load(&ini, ini_path)) return false;

    *block = (Block){ 0 };
    Util_CopyString(block->ini_path, sizeof(block->ini_path), ini_path);
    Util_CopyString(block->id,       sizeof(block->id),       Ini_GetOr(&ini, "block", "id", ""));
    Util_CopyString(block->name,     sizeof(block->name),     Ini_GetOr(&ini, "block", "name", ""));
    Util_CopyString(block->media_id, sizeof(block->media_id), Ini_GetOr(&ini, "block", "media", ""));
    bool has_start = Ini_GetInt64(&ini, "block", "start_ms", &block->start_ms);
    bool has_end   = Ini_GetInt64(&ini, "block", "end_ms", &block->end_ms);
    char where[PATH_LEN + 32];
    snprintf(where, sizeof(where), "%s [block] tags", ini_path);
    bool tags_ok   = Tag_ParseList(Ini_GetOr(&ini, "block", "tags", ""), block->tags, BLOCK_MAX_TAGS, &block->tag_count, where);
    Ini_Free(&ini);
    if (!tags_ok) return false;

    if (!Util_IsValidId(block->id)) {
        Error_Set("%s: missing or invalid [block] id", ini_path);
        return false;
    }
    if (!has_start || !has_end) {
        Error_Set("%s: start_ms and end_ms must be integers", ini_path);
        return false;
    }
    if (block->name[0] == '\0') Util_CopyString(block->name, sizeof(block->name), block->id);
    return true;
}

bool Block_Save(Project *project, Block *block)
{
    if (block->ini_path[0] == '\0') {
        char relative[PATH_LEN];
        snprintf(relative, sizeof(relative), "blocks/%s.ini", block->id);
        Project_Path(project, relative, block->ini_path, sizeof(block->ini_path));
    }
    Ini ini;
    if (!Ini_LoadOrEmpty(&ini, block->ini_path)) return false;
    Ini_Set(&ini, "block", "id", block->id);
    Ini_Set(&ini, "block", "name", block->name);
    Ini_Set(&ini, "block", "media", block->media_id);
    Ini_SetInt64(&ini, "block", "start_ms", block->start_ms);
    Ini_SetInt64(&ini, "block", "end_ms", block->end_ms);
    if (block->tag_count > 0) {
        char list[ID_LEN * BLOCK_MAX_TAGS];
        Tag_JoinList(block->tags, block->tag_count, list, sizeof(list));
        Ini_Set(&ini, "block", "tags", list);
    } else {
        Ini_Remove(&ini, "block", "tags");
    }
    bool ok = Ini_Save(&ini, block->ini_path);
    Ini_Free(&ini);
    return ok;
}
// < PERSISTENCE

// > QUERIES
int64_t Block_Duration(const Block *block)
{
    return block->end_ms - block->start_ms;
}

Block *Block_Find(Project *project, const char *id)
{
    for (int i = 0; i < project->block_count; i++) {
        if (strcmp(project->blocks[i].id, id) == 0) return &project->blocks[i];
    }
    return NULL;
}

// Checks timestamps against the media. Missing media is not an error here
// (it can be relinked later); an unknown media ID is.
bool Block_Check(Project *project, const Block *block)
{
    Media *media = Media_Find(project, block->media_id);
    if (media == NULL) {
        Error_Set("block '%s': unknown media '%s'", block->id, block->media_id);
        return false;
    }
    if (block->start_ms < 0) {
        Error_Set("block '%s': start_ms must be >= 0 (got %lld)", block->id, (long long)block->start_ms);
        return false;
    }
    if (block->end_ms <= block->start_ms) {
        Error_Set("block '%s': end_ms (%lld) must be greater than start_ms (%lld)",
            block->id, (long long)block->end_ms, (long long)block->start_ms);
        return false;
    }
    bool known_duration = media->duration_ms > 0;
    if (known_duration && block->end_ms > media->duration_ms) {
        Error_Set("block '%s': end_ms %lld is past the end of media '%s' (%lld ms)",
            block->id, (long long)block->end_ms, media->id, (long long)media->duration_ms);
        return false;
    }
    return true;
}

bool Block_UniqueId(Project *project, const char *base, char *out, size_t size)
{
    for (int attempt = 1; attempt < 10000; attempt++) {
        char candidate[ID_LEN];
        if (attempt == 1) Util_CopyString(candidate, sizeof(candidate), base);
        else              snprintf(candidate, sizeof(candidate), "%.50s_%d", base, attempt);
        char relative[PATH_LEN], ini_path[PATH_LEN];
        snprintf(relative, sizeof(relative), "blocks/%s.ini", candidate);
        Project_Path(project, relative, ini_path, sizeof(ini_path));
        if (Block_Find(project, candidate) == NULL && !Util_FileExists(ini_path)) {
            Util_CopyString(out, size, candidate);
            return true;
        }
    }
    Error_Set("cannot find a free block id for '%s'", base);
    return false;
}

int Block_ReferenceCount(Project *project, const char *id)
{
    int count = 0;
    for (int t = 0; t < project->timeline_count; t++) {
        Timeline *timeline = &project->timelines[t];
        for (int e = 0; e < timeline->entry_count; e++) {
            if (strcmp(timeline->entries[e], id) == 0) count++;
        }
        for (int t2 = 0; t2 < timeline->track_count; t2++) {
            for (int c = 0; c < timeline->tracks[t2].clip_count; c++) {
                if (strcmp(timeline->tracks[t2].clips[c].block, id) == 0) count++;
            }
        }
    }
    return count;
}
// < QUERIES

// > OPERATIONS
static bool CheckNewId(Project *project, const char *id)
{
    if (!Util_IsValidId(id)) {
        Error_Set("invalid block id '%s' (use letters, digits, '_', '-', '.')", id);
        return false;
    }
    char relative[PATH_LEN], ini_path[PATH_LEN];
    snprintf(relative, sizeof(relative), "blocks/%s.ini", id);
    Project_Path(project, relative, ini_path, sizeof(ini_path));
    if (Block_Find(project, id) != NULL || Util_FileExists(ini_path)) {
        Error_Set("block '%s' already exists", id);
        return false;
    }
    return true;
}

static bool AddBlock(Project *project, Block *block)
{
    if (!Block_Check(project, block)) return false;
    block->ini_path[0] = '\0';
    if (!Block_Save(project, block)) return false;
    ARRAY_RESERVE_ONE(project->blocks, project->block_count, project->block_cap);
    project->blocks[project->block_count++] = *block;
    return true;
}

bool Block_Create(Project *project, const char *media_id, const char *id, int64_t start_ms, int64_t end_ms, const char *name)
{
    if (!CheckNewId(project, id)) return false;
    Block block = { 0 };
    Util_CopyString(block.id, sizeof(block.id), id);
    Util_CopyString(block.name, sizeof(block.name), name != NULL && name[0] != '\0' ? name : id);
    Util_CopyString(block.media_id, sizeof(block.media_id), media_id);
    block.start_ms = start_ms;
    block.end_ms   = end_ms;
    return AddBlock(project, &block);
}

bool Block_Rename(Project *project, const char *id, const char *name)
{
    Block *block = Block_Find(project, id);
    if (block == NULL) {
        Error_Set("block '%s' not found", id);
        return false;
    }
    if (name[0] == '\0' || strchr(name, '\n') != NULL) {
        Error_Set("block name must be a non-empty single line");
        return false;
    }
    Util_CopyString(block->name, sizeof(block->name), name);
    return Block_Save(project, block);
}

bool Block_CopyTags(Project *project, const char *from_id, const char *to_id)
{
    Block *from = Block_Find(project, from_id);
    Block *to   = Block_Find(project, to_id);
    if (from == NULL || to == NULL) { Error_Set("block '%s' not found", from == NULL ? from_id : to_id); return false; }
    if (from->tag_count == 0) return true;
    memcpy(to->tags, from->tags, sizeof(to->tags));
    to->tag_count = from->tag_count;
    return Block_Save(project, to);
}

bool Block_Duplicate(Project *project, const char *id, const char *new_id)
{
    Block *source = Block_Find(project, id);
    if (source == NULL) {
        Error_Set("block '%s' not found", id);
        return false;
    }
    if (!CheckNewId(project, new_id)) return false;
    Block copy = *source;
    Util_CopyString(copy.id, sizeof(copy.id), new_id);
    return AddBlock(project, &copy);
}

// Changes the block definition, which affects every timeline entry using it.
bool Block_Trim(Project *project, const char *id, int64_t start_ms, int64_t end_ms)
{
    Block *block = Block_Find(project, id);
    if (block == NULL) {
        Error_Set("block '%s' not found", id);
        return false;
    }
    Block trimmed   = *block;
    trimmed.start_ms = start_ms;
    trimmed.end_ms   = end_ms;
    if (!Block_Check(project, &trimmed)) return false;
    *block = trimmed;
    return Block_Save(project, block);
}

// Non-destructive: the original block is untouched and two new blocks are created.
// `at_ms` is a source-media timestamp strictly inside the block.
bool Block_Split(Project *project, const char *id, int64_t at_ms, const char *first_id, const char *second_id,
                 char *out_first, char *out_second)
{
    Block *found = Block_Find(project, id);
    if (found == NULL) {
        Error_Set("block '%s' not found", id);
        return false;
    }
    Block source = *found;
    if (at_ms <= source.start_ms || at_ms >= source.end_ms) {
        Error_Set("split point %lld ms must be inside block '%s' (%lld..%lld ms, source time)",
            (long long)at_ms, id, (long long)source.start_ms, (long long)source.end_ms);
        return false;
    }

    char base[ID_LEN], first[ID_LEN], second[ID_LEN];
    if (first_id != NULL) Util_CopyString(first, sizeof(first), first_id);
    else { snprintf(base, sizeof(base), "%.54s_a", source.id); if (!Block_UniqueId(project, base, first, sizeof(first))) return false; }
    if (second_id != NULL) Util_CopyString(second, sizeof(second), second_id);
    else { snprintf(base, sizeof(base), "%.54s_b", source.id); if (!Block_UniqueId(project, base, second, sizeof(second))) return false; }
    if (strcmp(first, second) == 0) {
        Error_Set("split needs two different ids");
        return false;
    }
    if (!CheckNewId(project, first) || !CheckNewId(project, second)) return false;

    Block part_a = source;
    Block part_b = source;
    Util_CopyString(part_a.id, sizeof(part_a.id), first);
    Util_CopyString(part_b.id, sizeof(part_b.id), second);
    snprintf(part_a.name, sizeof(part_a.name), "%.120s (1)", source.name);
    snprintf(part_b.name, sizeof(part_b.name), "%.120s (2)", source.name);
    part_a.end_ms   = at_ms;
    part_b.start_ms = at_ms;
    if (!AddBlock(project, &part_a)) return false;
    if (!AddBlock(project, &part_b)) return false;
    if (out_first != NULL)  Util_CopyString(out_first, ID_LEN, first);
    if (out_second != NULL) Util_CopyString(out_second, ID_LEN, second);
    return true;
}

// Deleting a block that timelines still use is refused, unless the caller explicitly
// asks to also remove those references.
bool Block_Delete(Project *project, const char *id, bool remove_references)
{
    Block *block = Block_Find(project, id);
    if (block == NULL) {
        Error_Set("block '%s' not found", id);
        return false;
    }
    int references = Block_ReferenceCount(project, id);
    if (references > 0 && !remove_references) {
        Error_Set("block '%s' is used %d time(s) in timelines; remove those entries first (or use --force)", id, references);
        return false;
    }
    int in_albums = Album_BlockUseCount(project, id);
    if (in_albums > 0 && !remove_references) {
        Error_Set("block '%s' is in %d album place(s); take it out first (or use --force)", id, in_albums);
        return false;
    }
    if (in_albums > 0 && !Album_RemoveBlock(project, id)) return false;
    for (int t = 0; references > 0 && t < project->timeline_count; t++) {
        Timeline *timeline = &project->timelines[t];
        bool changed = false;
        for (int e = timeline->entry_count - 1; e >= 0; e--) {
            if (strcmp(timeline->entries[e], id) != 0) continue;
            memmove(&timeline->entries[e], &timeline->entries[e + 1], (size_t)(timeline->entry_count - e - 1) * ID_LEN);
            timeline->entry_count--;
            changed = true;
        }
        for (int tr = 0; tr < timeline->track_count; tr++) {
            Timeline_Track *track = &timeline->tracks[tr];
            for (int c = track->clip_count - 1; c >= 0; c--) {
                if (strcmp(track->clips[c].block, id) != 0) continue;
                memmove(&track->clips[c], &track->clips[c + 1], (size_t)(track->clip_count - c - 1) * sizeof(Timeline_Clip));
                track->clip_count--;
                changed = true;
            }
        }
        if (changed && !Timeline_Save(project, timeline)) return false;
    }

    block = Block_Find(project, id);
    if (!Util_RemoveFile(block->ini_path)) return false;
    int index = (int)(block - project->blocks);
    memmove(&project->blocks[index], &project->blocks[index + 1], (size_t)(project->block_count - index - 1) * sizeof(Block));
    project->block_count--;
    return true;
}
// < OPERATIONS
