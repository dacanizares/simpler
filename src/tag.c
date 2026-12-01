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
        Error_Set("tag '%s' is applied to %d media; remove it from them first (or --force)", id, uses);
        return false;
    }
    for (int i = 0; i < project->media_count; i++) {
        if (Media_HasTag(&project->media[i], id) && !Media_SetTag(project, project->media[i].id, id, false)) return false;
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
