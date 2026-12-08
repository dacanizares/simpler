#pragma once
// Blocks: named, reusable [start_ms, end_ms) ranges of one source media.
// A block is only a few lines of text; creating one never renders video. Blocks take the
// project's tags (`tags=a,b`) like media, and can be album items.

#include <stdbool.h>
#include <stdint.h>
#include "tag.h"
#include "util.h"

#define BLOCK_MAX_TAGS 32


struct Block {
    char    id[ID_LEN];
    char    name[NAME_LEN];
    char    media_id[ID_LEN];

    int64_t start_ms;
    int64_t end_ms;

    char    tags[BLOCK_MAX_TAGS][ID_LEN];   // Tag ids, in the order of `tags=` in the INI
    int     tag_count;

    char    ini_path[PATH_LEN];     // Where it was loaded from (empty for new blocks)
};

bool    Block_LoadFile(const char *ini_path, Block *block);
bool    Block_Save(Project *project, Block *block);
int64_t Block_Duration(const Block *block);
bool    Block_Check(Project *project, const Block *block);

Block  *Block_Find(Project *project, const char *id);
bool    Block_UniqueId(Project *project, const char *base, char *out, size_t size);
bool    Block_Create(Project *project, const char *media_id, const char *id, int64_t start_ms, int64_t end_ms, const char *name);
bool    Block_Rename(Project *project, const char *id, const char *name);
bool    Block_Duplicate(Project *project, const char *id, const char *new_id);
// Gives block `to_id` the tags of `from_id` (pieces cut from a block keep its tags).
bool    Block_CopyTags(Project *project, const char *from_id, const char *to_id);
bool    Block_Trim(Project *project, const char *id, int64_t start_ms, int64_t end_ms);
bool    Block_Split(Project *project, const char *id, int64_t at_ms, const char *first_id, const char *second_id,
                    char *out_first, char *out_second);
bool    Block_Delete(Project *project, const char *id, bool remove_references);
int     Block_ReferenceCount(Project *project, const char *id);
