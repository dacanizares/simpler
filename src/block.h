#pragma once
// Blocks: named, reusable [start_ms, end_ms) ranges of one source media.
// A block is only a few lines of text; creating one never renders video.

#include <stdbool.h>
#include <stdint.h>
#include "util.h"


typedef struct {
    char    id[ID_LEN];
    char    name[NAME_LEN];
    char    media_id[ID_LEN];

    int64_t start_ms;
    int64_t end_ms;

    char    ini_path[PATH_LEN];     // Where it was loaded from (empty for new blocks)
} Block;

bool    Block_LoadFile(const char *ini_path, Block *block);
bool    Block_Save(Project *project, Block *block);
int64_t Block_Duration(const Block *block);
bool    Block_Check(Project *project, const Block *block);

Block  *Block_Find(Project *project, const char *id);
bool    Block_UniqueId(Project *project, const char *base, char *out, size_t size);
bool    Block_Create(Project *project, const char *media_id, const char *id, int64_t start_ms, int64_t end_ms, const char *name);
bool    Block_Rename(Project *project, const char *id, const char *name);
bool    Block_Duplicate(Project *project, const char *id, const char *new_id);
bool    Block_Trim(Project *project, const char *id, int64_t start_ms, int64_t end_ms);
bool    Block_Split(Project *project, const char *id, int64_t at_ms, const char *first_id, const char *second_id,
                    char *out_first, char *out_second);
bool    Block_Delete(Project *project, const char *id, bool remove_references);
int     Block_ReferenceCount(Project *project, const char *id);
