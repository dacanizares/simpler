#include "media.h"
#include "ini.h"
#include "project.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// > PERSISTENCE
// `tags=a,b` -> media->tags. A bad id makes the file unreadable rather than dropping the tag.
static bool ParseTags(Media *media, const char *text, const char *ini_path)
{
    char list[ID_LEN * MEDIA_MAX_TAGS];
    Util_CopyString(list, sizeof(list), text);
    for (char *item = strtok(list, ","); item != NULL; item = strtok(NULL, ",")) {
        char *id = Util_Trim(item);
        if (id[0] == '\0') continue;
        if (!Util_IsValidId(id)) {
            Error_Set("%s: invalid tag id '%s' in [media] tags", ini_path, id);
            return false;
        }
        if (Media_HasTag(media, id)) continue;
        if (media->tag_count >= MEDIA_MAX_TAGS) {
            Error_Set("%s: more than %d tags", ini_path, MEDIA_MAX_TAGS);
            return false;
        }
        Util_CopyString(media->tags[media->tag_count++], ID_LEN, id);
    }
    return true;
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
