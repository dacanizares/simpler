#include "media.h"
#include "ini.h"
#include "project.h"

#include "album.h"
#include "block.h"
#include "moves.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

// > PERSISTENCE
// `tags=a,b` -> media->tags. A bad id makes the file unreadable rather than dropping the tag.
static bool ParseTags(Media *media, const char *text, const char *ini_path)
{
    char where[PATH_LEN + 32];
    snprintf(where, sizeof(where), "%s [media] tags", ini_path);
    return Tag_ParseList(text, media->tags, MEDIA_MAX_TAGS, &media->tag_count, where);
}

bool Media_LoadFile(const char *ini_path, Media *media)
{
    Ini ini;
    if (!Ini_Load(&ini, ini_path)) return false;

    *media = (Media){ 0 };
    Util_CopyString(media->ini_path, sizeof(media->ini_path), ini_path);
    Util_CopyString(media->id,   sizeof(media->id),   Ini_GetOr(&ini, "media", "id", ""));
    Util_CopyString(media->file, sizeof(media->file), Ini_GetOr(&ini, "media", "file", ""));

    int64_t number = 0;
    media->has_video = Ini_HasSection(&ini, "video");
    if (Ini_GetInt64(&ini, "video", "width", &number))       media->width = (int)number;
    if (Ini_GetInt64(&ini, "video", "height", &number))      media->height = (int)number;
    if (Ini_GetInt64(&ini, "video", "duration_ms", &number)) media->duration_ms = number;
    Util_CopyString(media->fps, sizeof(media->fps), Ini_GetOr(&ini, "video", "fps", ""));
    Util_CopyString(media->video_codec, sizeof(media->video_codec), Ini_GetOr(&ini, "video", "codec", ""));

    media->has_audio = Ini_HasSection(&ini, "audio");
    Util_CopyString(media->audio_codec, sizeof(media->audio_codec), Ini_GetOr(&ini, "audio", "codec", ""));
    if (Ini_GetInt64(&ini, "audio", "sample_rate", &number)) media->sample_rate = (int)number;
    if (Ini_GetInt64(&ini, "audio", "channels", &number))    media->channels = (int)number;
    // Audio-only files keep their duration in [audio]
    if (media->duration_ms == 0 && Ini_GetInt64(&ini, "audio", "duration_ms", &number)) media->duration_ms = number;
    bool tags_ok = ParseTags(media, Ini_GetOr(&ini, "media", "tags", ""), ini_path);
    Ini_Free(&ini);
    if (!tags_ok) return false;

    if (!Util_IsValidId(media->id)) {
        Error_Set("%s: missing or invalid [media] id", ini_path);
        return false;
    }
    if (media->file[0] == '\0') {
        Error_Set("%s: missing [media] file", ini_path);
        return false;
    }
    Media_ResolvePath(media);
    return true;
}

// Rewrites only the keys we own, so comments and extra keys survive.
bool Media_Save(const Media *media)
{
    Ini ini;
    if (!Ini_LoadOrEmpty(&ini, media->ini_path)) return false;

    Ini_Set(&ini, "media", "id", media->id);
    Ini_Set(&ini, "media", "file", media->file);
    if (media->tag_count > 0) {
        char list[ID_LEN * MEDIA_MAX_TAGS] = "";
        for (int i = 0; i < media->tag_count; i++) {
            if (i > 0) strncat(list, ",", sizeof(list) - strlen(list) - 1);
            strncat(list, media->tags[i], sizeof(list) - strlen(list) - 1);
        }
        Ini_Set(&ini, "media", "tags", list);
    } else {
        Ini_Remove(&ini, "media", "tags");
    }
    if (media->has_video) {
        Ini_SetInt64(&ini, "video", "width", media->width);
        Ini_SetInt64(&ini, "video", "height", media->height);
        Ini_Set(&ini, "video", "fps", media->fps);
        Ini_Set(&ini, "video", "codec", media->video_codec);
        Ini_SetInt64(&ini, "video", "duration_ms", media->duration_ms);
    } else {
        Ini_ClearSection(&ini, "video");
    }
    if (media->has_audio) {
        Ini_Set(&ini, "audio", "codec", media->audio_codec);
        Ini_SetInt64(&ini, "audio", "sample_rate", media->sample_rate);
        Ini_SetInt64(&ini, "audio", "channels", media->channels);
        if (!media->has_video) Ini_SetInt64(&ini, "audio", "duration_ms", media->duration_ms);
    } else {
        Ini_ClearSection(&ini, "audio");
    }
    bool ok = Ini_Save(&ini, media->ini_path);
    Ini_Free(&ini);
    return ok;
}

// Relative `file` values are relative to the directory holding the INI.
void Media_ResolvePath(Media *media)
{
    char ini_dir[PATH_LEN];
    Util_DirName(ini_dir, sizeof(ini_dir), media->ini_path);
    Util_JoinPath(media->path, sizeof(media->path), ini_dir, media->file);
    Util_NormalizePath(media->path);
    media->missing = !Util_FileExists(media->path);
}

void Media_ApplyProbe(Media *media, const Ffmpeg_ProbeInfo *info)
{
    media->has_video    = info->has_video;
    media->width        = info->width;
    media->height       = info->height;
    media->duration_ms  = info->duration_ms;
    media->has_audio    = info->has_audio;
    media->sample_rate  = info->sample_rate;
    media->channels     = info->channels;
    Util_CopyString(media->fps, sizeof(media->fps), info->fps);
    Util_CopyString(media->video_codec, sizeof(media->video_codec), info->video_codec);
    Util_CopyString(media->audio_codec, sizeof(media->audio_codec), info->audio_codec);
}
// < PERSISTENCE

// > LIBRARY
Media *Media_Find(Project *project, const char *id)
{
    for (int i = 0; i < project->media_count; i++) {
        if (strcmp(project->media[i].id, id) == 0) return &project->media[i];
    }
    return NULL;
}

// Paths inside the project are stored relative to media/, everything else absolute,
// so the project folder can be moved as a whole and external drives stay reachable.
static void MakeStoredPath(Project *project, const char *absolute_path, char *out, size_t size)
{
    char media_dir[PATH_LEN];
    Project_Path(project, "media", media_dir, sizeof(media_dir));
    size_t root_length = strlen(project->root);
    bool inside_project = strncmp(absolute_path, project->root, root_length) == 0 && absolute_path[root_length] == '/';
    if (inside_project) Util_RelativePath(out, size, media_dir, absolute_path);
    else                Util_CopyString(out, size, absolute_path);
}

static bool UniqueMediaId(Project *project, const char *base, char *out, size_t size)
{
    for (int attempt = 1; attempt < 10000; attempt++) {
        char candidate[ID_LEN];
        if (attempt == 1) Util_CopyString(candidate, sizeof(candidate), base);
        else              snprintf(candidate, sizeof(candidate), "%.50s_%d", base, attempt);
        char ini_path[PATH_LEN], name[ID_LEN + 8];
        snprintf(name, sizeof(name), "media/%s.ini", candidate);
        Project_Path(project, name, ini_path, sizeof(ini_path));
        if (Media_Find(project, candidate) == NULL && !Util_FileExists(ini_path)) {
            Util_CopyString(out, size, candidate);
            return true;
        }
    }
    Error_Set("cannot find a free media id for '%s'", base);
    return false;
}

bool Media_Import(Project *project, const char *source_path, const char *wanted_id, bool copy_into_project, Media **out_media)
{
    char absolute[PATH_LEN];
    if (!Util_AbsolutePath(absolute, sizeof(absolute), source_path)) return false;
    if (!Util_FileExists(absolute)) {
        Error_Set("file not found: %s", source_path);
        return false;
    }

    // Importing the same file twice just returns the existing entry.
    for (int i = 0; i < project->media_count; i++) {
        if (strcmp(project->media[i].path, absolute) == 0 && wanted_id == NULL) {
            if (out_media != NULL) *out_media = &project->media[i];
            return true;
        }
    }

    Ffmpeg_ProbeInfo info;
    if (!Ffmpeg_Probe(absolute, &info)) return false;

    char id[ID_LEN];
    if (wanted_id != NULL) {
        if (!Util_IsValidId(wanted_id)) {
            Error_Set("invalid media id '%s' (use letters, digits, '_', '-', '.')", wanted_id);
            return false;
        }
        if (Media_Find(project, wanted_id) != NULL) {
            Error_Set("media id '%s' already exists", wanted_id);
            return false;
        }
        Util_CopyString(id, sizeof(id), wanted_id);
    } else {
        char stem[PATH_LEN], base[ID_LEN];
        Util_StemName(stem, sizeof(stem), absolute);
        Util_MakeIdFrom(base, sizeof(base), stem);
        if (!UniqueMediaId(project, base, id, sizeof(id))) return false;
    }

    char media_path[PATH_LEN];
    Util_CopyString(media_path, sizeof(media_path), absolute);
    if (copy_into_project) {
        char media_dir[PATH_LEN], target[PATH_LEN];
        Project_Path(project, "media", media_dir, sizeof(media_dir));
        Util_JoinPath(target, sizeof(target), media_dir, Util_BaseName(absolute));
        if (strcmp(target, absolute) != 0) {
            if (Util_FileExists(target)) {
                Error_Set("'%s' already exists in media/; import it without --copy", Util_BaseName(absolute));
                return false;
            }
            if (!Util_CopyFile(absolute, target)) return false;
        }
        Util_CopyString(media_path, sizeof(media_path), target);
    }

    Media media = { 0 };
    char name[ID_LEN + 16];
    snprintf(name, sizeof(name), "media/%s.ini", id);
    Util_CopyString(media.id, sizeof(media.id), id);
    Project_Path(project, name, media.ini_path, sizeof(media.ini_path));
    MakeStoredPath(project, media_path, media.file, sizeof(media.file));
    Media_ApplyProbe(&media, &info);
    Media_ResolvePath(&media);
    if (!Media_Save(&media)) return false;

    ARRAY_RESERVE_ONE(project->media, project->media_count, project->media_cap);
    project->media[project->media_count++] = media;
    if (out_media != NULL) *out_media = &project->media[project->media_count - 1];
    return true;
}

// Points an existing media ID at a new file. Blocks keep referencing the same ID.
bool Media_Relink(Project *project, const char *id, const char *new_path)
{
    Media *media = Media_Find(project, id);
    if (media == NULL) {
        Error_Set("media '%s' not found", id);
        return false;
    }
    char absolute[PATH_LEN];
    if (!Util_AbsolutePath(absolute, sizeof(absolute), new_path)) return false;
    Ffmpeg_ProbeInfo info;
    if (!Ffmpeg_Probe(absolute, &info)) return false;

    Media updated = *media;
    MakeStoredPath(project, absolute, updated.file, sizeof(updated.file));
    Media_ApplyProbe(&updated, &info);
    Media_ResolvePath(&updated);
    if (!Media_Save(&updated)) return false;
    *media = updated;
    return true;
}

// Re-reads technical metadata from the file (e.g. after it was replaced).
bool Media_Refresh(Project *project, const char *id)
{
    Media *media = Media_Find(project, id);
    if (media == NULL) {
        Error_Set("media '%s' not found", id);
        return false;
    }
    Media_ResolvePath(media);
    Ffmpeg_ProbeInfo info;
    if (!Ffmpeg_Probe(media->path, &info)) return false;
    Media_ApplyProbe(media, &info);
    return Media_Save(media);
}

// Removes the media description (never the media file). Refuses while blocks use it.
bool Media_Remove(Project *project, const char *id)
{
    Media *media = Media_Find(project, id);
    if (media == NULL) {
        Error_Set("media '%s' not found", id);
        return false;
    }
    int users = 0;
    for (int i = 0; i < project->block_count; i++) {
        if (strcmp(project->blocks[i].media_id, id) == 0) users++;
    }
    if (users > 0) {
        Error_Set("media '%s' is used by %d block(s); delete those blocks first", id, users);
        return false;
    }
    if (Album_UseCount(project, id) > 0) {
        Error_Set("media '%s' is in %d album place(s); take it out of those albums first", id, Album_UseCount(project, id));
        return false;
    }
    if (!Util_RemoveFile(media->ini_path)) return false;
    int index = (int)(media - project->media);
    memmove(&project->media[index], &project->media[index + 1], (size_t)(project->media_count - index - 1) * sizeof(Media));
    project->media_count--;
    return true;
}
// < LIBRARY

// > THUMBNAILS
void Media_ThumbnailPath(Project *project, const Media *media, int64_t time_ms, int max_width, char *out_path, size_t out_size)
{
    char relative[PATH_LEN];
    snprintf(relative, sizeof(relative), "cache/thumbs/%s_%lld_w%d.png", media->id, (long long)time_ms, max_width);
    Project_Path(project, relative, out_path, out_size);
}

// Cached in cache/thumbs/. Safe to delete: it is regenerated on demand.
bool Media_Thumbnail(Project *project, const Media *media, int64_t time_ms, int max_width, char *out_path, size_t out_size)
{
    Media_ThumbnailPath(project, media, time_ms, max_width, out_path, out_size);
    if (Util_FileExists(out_path)) return true;
    if (media->missing) {
        Error_Set("media '%s' is missing: %s", media->id, media->path);
        return false;
    }
    if (!media->has_video) {
        Error_Set("media '%s' has no video", media->id);
        return false;
    }
    char thumbs_dir[PATH_LEN];
    Project_Path(project, "cache/thumbs", thumbs_dir, sizeof(thumbs_dir));
    if (!Util_MakeDirs(thumbs_dir)) return false;

    char temp_path[PATH_LEN + 16];
    snprintf(temp_path, sizeof(temp_path), "%s.tmp.png", out_path);
    if (!Ffmpeg_ExtractFrame(media->path, time_ms, max_width, temp_path)) return false;
    if (rename(temp_path, out_path) != 0) {
        Error_Set("cannot store thumbnail %s", out_path);
        return false;
    }
    return true;
}
// < THUMBNAILS

// > LIBRARY MAINTENANCE
static const char *MEDIA_EXTENSIONS[] = {
    "mp4", "mkv", "mov", "avi", "webm", "m4v", "mpg", "mpeg", "ts", "mts", "m2ts", "wmv", "flv", "3gp",
    "mp3", "wav", "m4a", "aac", "flac", "ogg", "opus", "wma",
};

bool Media_IsMediaFile(const char *path)
{
    const char *dot = strrchr(Util_BaseName(path), '.');
    if (dot == NULL) return false;
    for (size_t i = 0; i < sizeof(MEDIA_EXTENSIONS) / sizeof(MEDIA_EXTENSIONS[0]); i++) {
        if (strcasecmp(dot + 1, MEDIA_EXTENSIONS[i]) == 0) return true;
    }
    return false;
}

static bool IsKnownPath(Project *project, const char *absolute)
{
    for (int i = 0; i < project->media_count; i++) {
        if (strcmp(project->media[i].path, absolute) == 0) return true;
    }
    return false;
}

// Folders of the project that never hold source media.
static bool IsSkippedFolder(Project *project, const char *path)
{
    static const char *generated[] = { "cache", "export", "workspace" };
    for (size_t i = 0; i < sizeof(generated) / sizeof(generated[0]); i++) {
        char skip[PATH_LEN];
        Project_Path(project, generated[i], skip, sizeof(skip));
        if (strcmp(skip, path) == 0) return true;
    }
    return false;
}

static void ScanFolder(Project *project, const char *dir, int depth, Media_ScanResult *result)
{
    if (depth > 32 || IsSkippedFolder(project, dir)) return;
    DIR *handle = opendir(dir);
    if (handle == NULL) return;
    // Names first, sorted, so imports happen in a stable order.
    char **names = NULL;
    int count = 0, cap = 0;
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        ARRAY_RESERVE_ONE(names, count, cap);
        names[count++] = Util_StringDup(entry->d_name);
    }
    closedir(handle);
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            if (strcmp(names[j], names[i]) < 0) { char *t = names[i]; names[i] = names[j]; names[j] = t; }
        }
    }
    for (int i = 0; i < count; i++) {
        char path[PATH_LEN];
        Util_JoinPath(path, sizeof(path), dir, names[i]);
        struct stat info;
        if (lstat(path, &info) != 0 || S_ISLNK(info.st_mode)) continue;     // Symlinks could loop
        if (S_ISDIR(info.st_mode)) { ScanFolder(project, path, depth + 1, result); continue; }
        if (!S_ISREG(info.st_mode) || !Media_IsMediaFile(path)) continue;
        if (IsKnownPath(project, path)) { result->known++; continue; }
        if (Media_Import(project, path, NULL, false, NULL)) result->imported++;
        else result->failed++;
    }
    Util_FreeList(names, count);
}

bool Media_Scan(Project *project, const char *dir, Media_ScanResult *out)
{
    *out = (Media_ScanResult){ 0 };
    char absolute[PATH_LEN];
    if (!Util_AbsolutePath(absolute, sizeof(absolute), dir != NULL ? dir : project->root)) return false;
    if (!Util_DirExists(absolute)) {
        Error_Set("folder not found: %s", absolute);
        return false;
    }
    ScanFolder(project, absolute, 0, out);
    return true;
}

bool Media_Rename(Project *project, const char *id, const char *new_id)
{
    Media *media = Media_Find(project, id);
    if (media == NULL) { Error_Set("media '%s' not found", id); return false; }
    if (!Util_IsValidId(new_id)) { Error_Set("invalid media id '%s' (use letters, digits, '_', '-', '.')", new_id); return false; }
    if (strcmp(id, new_id) == 0) return true;
    if (Media_Find(project, new_id) != NULL) { Error_Set("media id '%s' already exists", new_id); return false; }

    char relative[ID_LEN + 16], new_ini[PATH_LEN];
    snprintf(relative, sizeof(relative), "media/%s.ini", new_id);
    Project_Path(project, relative, new_ini, sizeof(new_ini));
    if (Util_FileExists(new_ini)) { Error_Set("%s already exists", new_ini); return false; }

    // The INI text moves as it is (comments, unknown keys); then the id is written into it.
    Ini ini;
    if (!Ini_Load(&ini, media->ini_path)) return false;
    Ini_Set(&ini, "media", "id", new_id);
    bool saved = Ini_Save(&ini, new_ini);
    Ini_Free(&ini);
    if (!saved) return false;
    char old_ini[PATH_LEN];
    Util_CopyString(old_ini, sizeof(old_ini), media->ini_path);
    Util_CopyString(media->id, sizeof(media->id), new_id);
    Util_CopyString(media->ini_path, sizeof(media->ini_path), new_ini);

    // Blocks first, the old INI last: an interruption leaves both INIs, never a dangling block.
    bool ok = true;
    for (int i = 0; i < project->block_count && ok; i++) {
        Block *block = &project->blocks[i];
        if (strcmp(block->media_id, id) != 0) continue;
        Util_CopyString(block->media_id, sizeof(block->media_id), new_id);
        ok = Block_Save(project, block);
    }
    if (ok) ok = Album_RenameMedia(project, id, new_id);
    if (ok) ok = Util_RemoveFile(old_ini);
    return ok;
}

bool Media_Move(Project *project, const char *id, const char *new_path)
{
    Media *media = Media_Find(project, id);
    if (media == NULL) { Error_Set("media '%s' not found", id); return false; }
    if (media->missing) { Error_Set("media '%s' is missing: relink it instead of moving", id); return false; }
    char target[PATH_LEN];
    // A relative destination is relative to the project directory. An existing folder, or a
    // path ending in '/', keeps the file name.
    if (Util_IsAbsolutePath(new_path)) Util_CopyString(target, sizeof(target), new_path);
    else Project_Path(project, new_path, target, sizeof(target));
    size_t length = strlen(new_path);
    bool folder_given = length > 0 && new_path[length - 1] == '/';
    if (folder_given || Util_DirExists(target)) {
        char inside[PATH_LEN];
        Util_JoinPath(inside, sizeof(inside), target, Util_BaseName(media->path));
        Util_CopyString(target, sizeof(target), inside);
    }
    Util_NormalizePath(target);
    if (strcmp(target, media->path) == 0) return true;
    struct stat info;
    if (lstat(target, &info) == 0) { Error_Set("%s already exists; nothing was moved", target); return false; }

    char folder[PATH_LEN];
    Util_DirName(folder, sizeof(folder), target);
    if (!Util_DirExists(folder) && !Util_MakeDirs(folder)) return false;
    char source[PATH_LEN];
    Util_CopyString(source, sizeof(source), media->path);
    if (rename(source, target) != 0) {
        if (errno == EXDEV) Error_Set("cannot move '%s' to another disk (it would need a copy); copy it yourself and use replace", id);
        else Error_Set("cannot move %s: %s", source, strerror(errno));
        return false;
    }

    // Every media of that file follows it (two ids can share one file after a relink).
    bool ok = true;
    int saved = 0;
    for (int i = 0; i < project->media_count && ok; i++) {
        if (strcmp(project->media[i].path, source) != 0) continue;
        Media updated = project->media[i];
        MakeStoredPath(project, target, updated.file, sizeof(updated.file));
        Media_ResolvePath(&updated);
        ok = Media_Save(&updated);
        if (ok) saved++;
    }
    if (ok) ok = Moves_Record(project, id, source, target);
    if (!ok) {
        // Put the file and the INIs back so the project still matches the disk.
        char reason[512];
        Util_CopyString(reason, sizeof(reason), Error_Get());
        rename(target, source);
        for (int i = 0; i < project->media_count && saved > 0; i++) {
            if (strcmp(project->media[i].path, source) != 0) continue;
            Media_Save(&project->media[i]);
            saved--;
        }
        Error_Set("move of '%s' undone: %s", id, reason);
        return false;
    }
    for (int i = 0; i < project->media_count; i++) {
        if (strcmp(project->media[i].path, source) != 0) continue;
        MakeStoredPath(project, target, project->media[i].file, sizeof(project->media[i].file));
        Media_ResolvePath(&project->media[i]);
    }
    return true;
}

bool Media_Replace(Project *project, const char *id, const char *new_path, bool force)
{
    Media *media = Media_Find(project, id);
    if (media == NULL) { Error_Set("media '%s' not found", id); return false; }
    char absolute[PATH_LEN];
    if (!Util_AbsolutePath(absolute, sizeof(absolute), new_path)) return false;
    Ffmpeg_ProbeInfo info;
    if (!Ffmpeg_Probe(absolute, &info)) return false;
    if (!force) {
        for (int i = 0; i < project->block_count; i++) {
            const Block *block = &project->blocks[i];
            if (strcmp(block->media_id, id) == 0 && block->end_ms > info.duration_ms) {
                Error_Set("block '%s' ends at %lld ms but the new file lasts %lld ms (use force to replace anyway)",
                          block->id, (long long)block->end_ms, (long long)info.duration_ms);
                return false;
            }
        }
    }
    return Media_Relink(project, id, absolute);
}

static bool FindByName(const char *dir, const char *name, int depth, char *found, size_t size, int *matches)
{
    if (depth > 32) return false;
    DIR *handle = opendir(dir);
    if (handle == NULL) return false;
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL && *matches < 2) {
        if (entry->d_name[0] == '.') continue;
        char path[PATH_LEN];
        Util_JoinPath(path, sizeof(path), dir, entry->d_name);
        struct stat info;
        if (lstat(path, &info) != 0 || S_ISLNK(info.st_mode)) continue;
        if (S_ISDIR(info.st_mode)) FindByName(path, name, depth + 1, found, size, matches);
        else if (S_ISREG(info.st_mode) && strcmp(entry->d_name, name) == 0) {
            if (++*matches == 1) Util_CopyString(found, size, path);
        }
    }
    closedir(handle);
    return *matches == 1;
}

int Media_FindMissing(Project *project, int *still_missing)
{
    int found_count = 0, missing = 0;
    for (int i = 0; i < project->media_count; i++) {
        Media *media = &project->media[i];
        if (!media->missing) continue;
        char found[PATH_LEN];
        int matches = 0;
        // Only an unambiguous match (one file with that name) is relinked.
        if (FindByName(project->root, Util_BaseName(media->path), 0, found, sizeof(found), &matches) &&
            Media_Relink(project, media->id, found)) found_count++;
        else missing++;
    }
    if (still_missing != NULL) *still_missing = missing;
    return found_count;
}
// < LIBRARY MAINTENANCE
