#pragma once
// Tags: a project-wide list in project.ini [tags] (id=name), applied to media with
// `tags=id,id` in each media INI.

#include <stdbool.h>
#include "util.h"

typedef struct Media Media;

typedef struct {
    char    id[ID_LEN];
    char    name[NAME_LEN];
} Tag;

Tag    *Tag_Find(Project *project, const char *id);
bool    Tag_Create(Project *project, const char *id, const char *name);
bool    Tag_Rename(Project *project, const char *id, const char *name);
bool    Tag_Delete(Project *project, const char *id, bool force);
int     Tag_UseCount(Project *project, const char *id);

bool    Media_HasTag(const Media *media, const char *tag_id);
bool    Media_SetTag(Project *project, const char *media_id, const char *tag_id, bool applied);
