#include "album.h"
#include "ini.h"
#include "project.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// > PERSISTENCE
typedef struct {
    long    order;
    int     file_index;
    char    item[ALBUM_ITEM_LEN];
} AlbumItem;

static int CompareItems(const void *a, const void *b)
{
    const AlbumItem *left = a, *right = b;
    if (left->order != right->order) return left->order < right->order ? -1 : 1;
    return left->file_index - right->file_index;
}

bool Album_LoadFile(const char *ini_path, Album *album)
{
    Ini ini;
    if (!Ini_Load(&ini, ini_path)) return false;
    *album = (Album){ 0 };
    Util_CopyString(album->ini_path, sizeof(album->ini_path), ini_path);
    Util_StemName(album->id, sizeof(album->id), ini_path);
    Util_CopyString(album->name, sizeof(album->name), Ini_GetOr(&ini, "album", "name", album->id));
    int64_t order = 0;
    if (Ini_GetInt64(&ini, "album", "order", &order)) album->order = (int)order;

    // [items] keys are ordering numbers, like a timeline [sequence].
    AlbumItem *items = NULL;
    int count = 0, cap = 0;
    bool ok = true;
    for (int i = 0; i < ini.count && ok; i++) {
        const Ini_Line *line = &ini.lines[i];
        if (line->type != EIni_Line_Pair || strcmp(line->section, "items") != 0) continue;
        char *end = NULL;
        long key = strtol(line->key, &end, 10);
        if (end == line->key || *end != '\0') {
            Error_Set("%s: items key '%s' must be a number", ini_path, line->key);
            ok = false;
            break;
        }
        ARRAY_RESERVE_ONE(items, count, cap);
        items[count] = (AlbumItem){ .order = key, .file_index = i };
        Util_CopyString(items[count].item, ALBUM_ITEM_LEN, line->value);
        count++;
    }
    Ini_Free(&ini);
    if (ok && count > 1) qsort(items, (size_t)count, sizeof(AlbumItem), CompareItems);
    for (int i = 0; ok && i < count; i++) {
        ARRAY_RESERVE_ONE(album->items, album->item_count, album->item_cap);
        Util_CopyString(album->items[album->item_count++], ALBUM_ITEM_LEN, items[i].item);
    }
    free(items);
    if (!ok) Album_Free(album);
    return ok;
}

bool Album_Save(Project *project, Album *album)
{
    if (album->ini_path[0] == '\0') {
        char relative[PATH_LEN];
        snprintf(relative, sizeof(relative), "albums/%s.ini", album->id);
        Project_Path(project, relative, album->ini_path, sizeof(album->ini_path));
        char dir[PATH_LEN];
        Project_Path(project, "albums", dir, sizeof(dir));
        if (!Util_MakeDirs(dir)) return false;
    }
    Ini ini;
    if (!Ini_LoadOrEmpty(&ini, album->ini_path)) return false;
    Ini_Set(&ini, "album", "name", album->name);
    Ini_SetInt64(&ini, "album", "order", album->order);
    // Renumbered on every save: 0001, 0002, ...
    Ini_ClearSection(&ini, "items");
    Ini_EnsureSection(&ini, "items");
    for (int i = 0; i < album->item_count; i++) {
        char key[16];
        snprintf(key, sizeof(key), "%04d", i + 1);
        Ini_Set(&ini, "items", key, album->items[i]);
    }
    bool ok = Ini_Save(&ini, album->ini_path);
    Ini_Free(&ini);
    return ok;
}

void Album_Free(Album *album)
{
    free(album->items);
    album->items = NULL;
    album->item_count = album->item_cap = 0;
}

static int CompareAlbums(const void *a, const void *b)
{
    const Album *left = a, *right = b;
    if (left->order != right->order) return left->order < right->order ? -1 : 1;
    return strcmp(left->id, right->id);
}

void Album_Sort(Project *project)
{
    if (project->album_count > 1) qsort(project->albums, (size_t)project->album_count, sizeof(Album), CompareAlbums);
}
// < PERSISTENCE

// > OPERATIONS
Album *Album_Find(Project *project, const char *id)
{
    for (int i = 0; i < project->album_count; i++) {
        if (strcmp(project->albums[i].id, id) == 0) return &project->albums[i];
    }
    return NULL;
}

static Album *AlbumOrError(Project *project, const char *id)
{
    Album *album = Album_Find(project, id);
    if (album == NULL) Error_Set("album '%s' not found", id);
    return album;
}

bool Album_Create(Project *project, const char *id, const char *name)
{
    if (!Util_IsValidId(id)) { Error_Set("invalid album id '%s' (use letters, digits, '_', '-', '.')", id); return false; }
    if (Album_Find(project, id) != NULL) { Error_Set("album '%s' already exists", id); return false; }
    Album album = { 0 };
    Util_CopyString(album.id, sizeof(album.id), id);
    Util_CopyString(album.name, sizeof(album.name), name != NULL && name[0] != '\0' ? name : id);
    for (int i = 0; i < project->album_count; i++) {
        if (project->albums[i].order >= album.order) album.order = project->albums[i].order + 1;
    }
    if (!Album_Save(project, &album)) return false;
    ARRAY_RESERVE_ONE(project->albums, project->album_count, project->album_cap);
    project->albums[project->album_count++] = album;
    Album_Sort(project);
    return true;
}

bool Album_Delete(Project *project, const char *id)
{
    Album *album = AlbumOrError(project, id);
    if (album == NULL) return false;
    if (!Util_RemoveFile(album->ini_path)) return false;
    Album_Free(album);
    int index = (int)(album - project->albums);
    memmove(&project->albums[index], &project->albums[index + 1], (size_t)(project->album_count - index - 1) * sizeof(Album));
    project->album_count--;
    return true;
}

bool Album_Rename(Project *project, const char *id, const char *name)
{
    Album *album = AlbumOrError(project, id);
    if (album == NULL) return false;
    Util_CopyString(album->name, sizeof(album->name), name);
    return Album_Save(project, album);
}

const char *Album_ItemBlock(const char *item)
{
    size_t prefix = strlen(ALBUM_BLOCK_PREFIX);
    return strncmp(item, ALBUM_BLOCK_PREFIX, prefix) == 0 ? item + prefix : NULL;
}

bool Album_Add(Project *project, const char *id, const char *item)
{
    Album *album = AlbumOrError(project, id);
    if (album == NULL) return false;
    const char *block_id = Album_ItemBlock(item);
    if (block_id != NULL && Block_Find(project, block_id) == NULL) { Error_Set("block '%s' not found", block_id); return false; }
    if (block_id == NULL && Media_Find(project, item) == NULL) { Error_Set("media '%s' not found (blocks are written block:ID)", item); return false; }
    ARRAY_RESERVE_ONE(album->items, album->item_count, album->item_cap);
    Util_CopyString(album->items[album->item_count++], ALBUM_ITEM_LEN, item);
    return Album_Save(project, album);
}

static bool CheckItem(const Album *album, int index)
{
    if (index < 0 || index >= album->item_count) {
        Error_Set("position %d is out of range (album '%s' has %d items)", index + 1, album->id, album->item_count);
        return false;
    }
    return true;
}

bool Album_RemoveItem(Project *project, const char *id, int index)
{
    Album *album = AlbumOrError(project, id);
    if (album == NULL || !CheckItem(album, index)) return false;
    memmove(&album->items[index], &album->items[index + 1], (size_t)(album->item_count - index - 1) * ALBUM_ITEM_LEN);
    album->item_count--;
    return Album_Save(project, album);
}

bool Album_MoveItem(Project *project, const char *id, int from, int to)
{
    Album *album = AlbumOrError(project, id);
    if (album == NULL || !CheckItem(album, from) || !CheckItem(album, to)) return false;
    if (from == to) return true;
    char moving[ALBUM_ITEM_LEN];
    Util_CopyString(moving, sizeof(moving), album->items[from]);
    if (from < to) memmove(&album->items[from], &album->items[from + 1], (size_t)(to - from) * ALBUM_ITEM_LEN);
    else           memmove(&album->items[to + 1], &album->items[to], (size_t)(from - to) * ALBUM_ITEM_LEN);
    Util_CopyString(album->items[to], ALBUM_ITEM_LEN, moving);
    return Album_Save(project, album);
}

bool Album_MoveAlbum(Project *project, const char *id, int position)
{
    Album *album = AlbumOrError(project, id);
    if (album == NULL) return false;
    if (position < 0 || position >= project->album_count) {
        Error_Set("album position %d is out of range (1..%d)", position + 1, project->album_count);
        return false;
    }
    // Rebuild the order: the others keep their sequence, `id` goes to `position`.
    char moving[ID_LEN];
    Util_CopyString(moving, sizeof(moving), id);
    int from = (int)(album - project->albums);
    Album taken = project->albums[from];
    memmove(&project->albums[from], &project->albums[from + 1], (size_t)(project->album_count - from - 1) * sizeof(Album));
    memmove(&project->albums[position + 1], &project->albums[position], (size_t)(project->album_count - 1 - position) * sizeof(Album));
    project->albums[position] = taken;
    for (int i = 0; i < project->album_count; i++) {
        project->albums[i].order = i + 1;
        if (!Album_Save(project, &project->albums[i])) return false;
    }
    return true;
}

int Album_UseCount(Project *project, const char *media_id)
{
    int count = 0;
    for (int a = 0; a < project->album_count; a++) {
        for (int i = 0; i < project->albums[a].item_count; i++) count += strcmp(project->albums[a].items[i], media_id) == 0;
    }
    return count;
}

bool Album_RenameMedia(Project *project, const char *media_id, const char *new_id)
{
    for (int a = 0; a < project->album_count; a++) {
        Album *album = &project->albums[a];
        bool changed = false;
        for (int i = 0; i < album->item_count; i++) {
            if (strcmp(album->items[i], media_id) != 0) continue;
            Util_CopyString(album->items[i], ALBUM_ITEM_LEN, new_id);
            changed = true;
        }
        if (changed && !Album_Save(project, album)) return false;
    }
    return true;
}

int Album_BlockUseCount(Project *project, const char *block_id)
{
    int count = 0;
    for (int a = 0; a < project->album_count; a++) {
        for (int i = 0; i < project->albums[a].item_count; i++) {
            const char *item_block = Album_ItemBlock(project->albums[a].items[i]);
            count += item_block != NULL && strcmp(item_block, block_id) == 0;
        }
    }
    return count;
}

bool Album_RemoveBlock(Project *project, const char *block_id)
{
    for (int a = 0; a < project->album_count; a++) {
        Album *album = &project->albums[a];
        bool changed = false;
        for (int i = album->item_count - 1; i >= 0; i--) {
            const char *item_block = Album_ItemBlock(album->items[i]);
            if (item_block == NULL || strcmp(item_block, block_id) != 0) continue;
            memmove(&album->items[i], &album->items[i + 1], (size_t)(album->item_count - i - 1) * ALBUM_ITEM_LEN);
            album->item_count--;
            changed = true;
        }
        if (changed && !Album_Save(project, album)) return false;
    }
    return true;
}
// < OPERATIONS
