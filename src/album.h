#pragma once
// Albums: ordered collections of media (music albums, folders of takes...), one file each in
// albums/<id>.ini. A media can be in any number of albums; albums never copy media data.
//
//   [album]
//   name=Road trip
//   order=1                 ; position among the albums (lower first)
//   [items]
//   0001=song_one           ; media IDs, played/listed in numeric key order
//   0002=block:chorus       ; a block (a piece of a media) with the "block:" prefix

#include <stdbool.h>
#include "util.h"

#define ALBUM_BLOCK_PREFIX  "block:"
#define ALBUM_ITEM_LEN      (ID_LEN + 8)

typedef struct {
    char    id[ID_LEN];             // File stem: albums/<id>.ini
    char    name[NAME_LEN];
    int     order;
    char    ini_path[PATH_LEN];
    char    (*items)[ALBUM_ITEM_LEN];   // Media IDs or "block:<id>", in album order
    int     item_count;
    int     item_cap;
} Album;

bool    Album_LoadFile(const char *ini_path, Album *album);
bool    Album_Save(Project *project, Album *album);
void    Album_Free(Album *album);
// Albums sorted by `order`, then id.
void    Album_Sort(Project *project);

Album  *Album_Find(Project *project, const char *id);
bool    Album_Create(Project *project, const char *id, const char *name);
// Deletes the album file only; its media stay in the library.
bool    Album_Delete(Project *project, const char *id);
bool    Album_Rename(Project *project, const char *id, const char *name);
// Appends a media ID, or "block:<id>" for a block.
bool    Album_Add(Project *project, const char *id, const char *item);
// The block id of a "block:<id>" item, or NULL for a media item.
const char *Album_ItemBlock(const char *item);
bool    Album_RemoveItem(Project *project, const char *id, int index);
bool    Album_MoveItem(Project *project, const char *id, int from, int to);
// Moves an album to position `position` among the albums (0 = first); renumbers every order.
bool    Album_MoveAlbum(Project *project, const char *id, int position);
int     Album_UseCount(Project *project, const char *media_id);
int     Album_BlockUseCount(Project *project, const char *block_id);
// Takes a deleted block out of every album.
bool    Album_RemoveBlock(Project *project, const char *block_id);
// Points every album item `media_id` at `new_id` (media rename). Returns false on a save error.
bool    Album_RenameMedia(Project *project, const char *media_id, const char *new_id);
