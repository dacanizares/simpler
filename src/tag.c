#include "tag.h"
#include "ini.h"
#include "project.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// > TAG LIST
Tag *Tag_Find(Project *project, const char *id)
{
    for (int i = 0; i < project->tag_count; i++) {
        if (strcmp(project->tags[i].id, id) == 0) return &project->tags[i];
    }
    return NULL;
}

int Tag_UseCount(Project *project, const char *id)
{
    int count = 0;
    for (int i = 0; i < project->media_count; i++) {
        if (Media_HasTag(&project->media[i], id)) count++;
    }
    for (int i = 0; i < project->block_count; i++) {
        if (Block_HasTag(&project->blocks[i], id)) count++;
    }
    return count;
}

// Writes one key of project.ini [tags] (NULL removes it), keeping everything else.
static bool SaveTagKey(Project *project, const char *id, const char *name)
{
    char ini_path[PATH_LEN];
    Project_Path(project, PROJECT_FILE, ini_path, sizeof(ini_path));
    Ini ini;
    if (!Ini_LoadOrEmpty(&ini, ini_path)) return false;
    if (name != NULL) Ini_Set(&ini, "tags", id, name);
    else              Ini_Remove(&ini, "tags", id);
    bool ok = Ini_Save(&ini, ini_path);
    Ini_Free(&ini);
    return ok;
}

static bool CheckTagName(const char *name)
{
    if (strchr(name, '\n') != NULL || strchr(name, '\r') != NULL) {
        Error_Set("a tag name must be a single line");
        return false;
    }
    return true;
}

bool Tag_Create(Project *project, const char *id, const char *name)
{
    if (!Util_IsValidId(id)) {
        Error_Set("invalid tag id '%s' (use letters, digits, '_', '-', '.')", id);
        return false;
    }
    if (Tag_Find(project, id) != NULL) {
        Error_Set("tag '%s' already exists", id);
        return false;
    }
    Tag tag = { 0 };
    Util_CopyString(tag.id, sizeof(tag.id), id);
    Util_CopyString(tag.name, sizeof(tag.name), name != NULL && name[0] != '\0' ? name : id);
    if (!CheckTagName(tag.name)) return false;
    if (!SaveTagKey(project, tag.id, tag.name)) return false;
    ARRAY_RESERVE_ONE(project->tags, project->tag_count, project->tag_cap);
    project->tags[project->tag_count++] = tag;
    return true;
}

bool Tag_Rename(Project *project, const char *id, const char *name)
{
    Tag *tag = Tag_Find(project, id);
    if (tag == NULL) {
        Error_Set("tag '%s' not found", id);
        return false;
    }
    const char *new_name = name[0] != '\0' ? name : id;
    if (!CheckTagName(new_name)) return false;
    if (!SaveTagKey(project, id, new_name)) return false;
    Util_CopyString(tag->name, sizeof(tag->name), new_name);
    return true;
}

// Refuses while media use the tag, unless `force`: then it is taken off those media first.
bool Tag_Delete(Project *project, const char *id, bool force)
{
    Tag *tag = Tag_Find(project, id);
    if (tag == NULL) {
        Error_Set("tag '%s' not found", id);
        return false;
    }
    int uses = Tag_UseCount(project, id);
    if (uses > 0 && !force) {
        Error_Set("tag '%s' is applied to %d media/block(s); remove it from them first (or --force)", id, uses);
        return false;
    }
    for (int i = 0; i < project->media_count; i++) {
        if (Media_HasTag(&project->media[i], id) && !Media_SetTag(project, project->media[i].id, id, false)) return false;
    }
    for (int i = 0; i < project->block_count; i++) {
        if (Block_HasTag(&project->blocks[i], id) && !Block_SetTag(project, project->blocks[i].id, id, false)) return false;
    }
    if (!SaveTagKey(project, id, NULL)) return false;
    tag = Tag_Find(project, id);
    int index = (int)(tag - project->tags);
    memmove(&project->tags[index], &project->tags[index + 1], (size_t)(project->tag_count - index - 1) * sizeof(Tag));
    project->tag_count--;
    return true;
}
// < TAG LIST

// > MEDIA TAGS
bool Media_HasTag(const Media *media, const char *tag_id)
{
    for (int i = 0; i < media->tag_count; i++) {
        if (strcmp(media->tags[i], tag_id) == 0) return true;
    }
    return false;
}

bool Media_SetTag(Project *project, const char *media_id, const char *tag_id, bool applied)
{
    Media *media = Media_Find(project, media_id);
    if (media == NULL) {
        Error_Set("media '%s' not found", media_id);
        return false;
    }
    if (Media_HasTag(media, tag_id) == applied) return true;

    Media updated = *media;
    if (applied) {
        if (Tag_Find(project, tag_id) == NULL) {
            Error_Set("tag '%s' does not exist; create it first", tag_id);
            return false;
        }
        if (updated.tag_count >= MEDIA_MAX_TAGS) {
            Error_Set("media '%s' already has %d tags (the maximum)", media_id, MEDIA_MAX_TAGS);
            return false;
        }
        Util_CopyString(updated.tags[updated.tag_count], ID_LEN, tag_id);
        updated.tag_count++;
    } else {
        int kept = 0;
        for (int i = 0; i < updated.tag_count; i++) {
            if (strcmp(updated.tags[i], tag_id) != 0) Util_CopyString(updated.tags[kept++], ID_LEN, updated.tags[i]);
        }
        updated.tag_count = kept;
    }
    if (!Media_Save(&updated)) return false;
    *media = updated;
    return true;
}
// < MEDIA TAGS

// > TAG LISTS
bool Tag_ParseList(const char *text, char (*tags)[ID_LEN], int max, int *count, const char *where)
{
    char list[ID_LEN * 64];
    Util_CopyString(list, sizeof(list), text);
    for (char *item = strtok(list, ","); item != NULL; item = strtok(NULL, ",")) {
        char *id = Util_Trim(item);
        if (id[0] == '\0') continue;
        if (!Util_IsValidId(id)) {
            Error_Set("%s: invalid tag id '%s'", where, id);
            return false;
        }
        bool known = false;
        for (int i = 0; i < *count && !known; i++) known = strcmp(tags[i], id) == 0;
        if (known) continue;
        if (*count >= max) {
            Error_Set("%s: more than %d tags", where, max);
            return false;
        }
        Util_CopyString(tags[(*count)++], ID_LEN, id);
    }
    return true;
}

void Tag_JoinList(char (*tags)[ID_LEN], int count, char *out, size_t size)
{
    out[0] = '\0';
    for (int i = 0; i < count; i++) {
        if (i > 0) strncat(out, ",", size - strlen(out) - 1);
        strncat(out, tags[i], size - strlen(out) - 1);
    }
}
// < TAG LISTS

// > BLOCK TAGS
bool Block_HasTag(const Block *block, const char *tag_id)
{
    for (int i = 0; i < block->tag_count; i++) {
        if (strcmp(block->tags[i], tag_id) == 0) return true;
    }
    return false;
}

bool Block_SetTag(Project *project, const char *block_id, const char *tag_id, bool applied)
{
    Block *block = Block_Find(project, block_id);
    if (block == NULL) {
        Error_Set("block '%s' not found", block_id);
        return false;
    }
    if (Block_HasTag(block, tag_id) == applied) return true;
    Block updated = *block;
    if (applied) {
        if (Tag_Find(project, tag_id) == NULL) {
            Error_Set("tag '%s' does not exist; create it first", tag_id);
            return false;
        }
        if (updated.tag_count >= BLOCK_MAX_TAGS) {
            Error_Set("block '%s' already has %d tags (the maximum)", block_id, BLOCK_MAX_TAGS);
            return false;
        }
        Util_CopyString(updated.tags[updated.tag_count++], ID_LEN, tag_id);
    } else {
        int kept = 0;
        for (int i = 0; i < updated.tag_count; i++) {
            if (strcmp(updated.tags[i], tag_id) != 0) Util_CopyString(updated.tags[kept++], ID_LEN, updated.tags[i]);
        }
        updated.tag_count = kept;
    }
    if (!Block_Save(project, &updated)) return false;
    *block = updated;
    return true;
}
// < BLOCK TAGS
