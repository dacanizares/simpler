#pragma once
// Media library: one INI per source file in <project>/media/.
// The media file itself is never modified or deleted; it moves only with Media_Move.

#include <stdbool.h>
#include <stdint.h>
#include "ffmpeg.h"
#include "tag.h"
#include "util.h"

#define MEDIA_MAX_TAGS 32


struct Media {
    char    id[ID_LEN];
    char    file[PATH_LEN];         // As written in the INI: relative to media/ or absolute
    char    ini_path[PATH_LEN];     // Absolute path of the INI describing this media
    char    path[PATH_LEN];         // Resolved absolute path of the media file
    bool    missing;                // File not found at `path`

    bool    has_video;
    int     width;
    int     height;
    char    fps[32];
    char    video_codec[32];
    int64_t duration_ms;

    bool    has_audio;
    char    audio_codec[32];
    int     sample_rate;
    int     channels;

    char    tags[MEDIA_MAX_TAGS][ID_LEN];   // Tag ids, in the order of `tags=` in the INI
    int     tag_count;
};

bool    Media_LoadFile(const char *ini_path, Media *media);
bool    Media_Save(const Media *media);
void    Media_ResolvePath(Media *media);
void    Media_ApplyProbe(Media *media, const Ffmpeg_ProbeInfo *info);

Media  *Media_Find(Project *project, const char *id);
bool    Media_Import(Project *project, const char *source_path, const char *wanted_id, bool copy_into_project, Media **out_media);
bool    Media_Relink(Project *project, const char *id, const char *new_path);
bool    Media_Refresh(Project *project, const char *id);
bool    Media_Remove(Project *project, const char *id);

// Imports every media file (by extension) under `dir`, recursively, skipping the project's
// cache/, export/ and workspace/ folders, hidden entries and files already in the library.
// Counts what was added, what was already known and what could not be read.
typedef struct { int imported, known, failed; } Media_ScanResult;
bool    Media_Scan(Project *project, const char *dir, Media_ScanResult *out);
bool    Media_IsMediaFile(const char *path);
// Changes a media ID: its INI (comments and unknown keys kept) moves to media/<new>.ini and every
// block that uses it is updated. Workspace players are updated by Workspace_RenameSource.
bool    Media_Rename(Project *project, const char *id, const char *new_id);
// Moves or renames the media file itself on disk (explicit user request only): rename(2) on the
// same filesystem, never overwriting and never copying. `file=` is updated.
bool    Media_Move(Project *project, const char *id, const char *new_path);
// Points a media at another file (a better encode of the same footage, for example). Refuses
// when a block of it would end past the new file's duration, unless `force`.
bool    Media_Replace(Project *project, const char *id, const char *new_path, bool force);
// Relinks each missing media to the one file under the project directory with the same name.
// Returns how many were found; `still_missing` counts the rest.
int     Media_FindMissing(Project *project, int *still_missing);
bool    Media_Thumbnail(Project *project, const Media *media, int64_t time_ms, int max_width, char *out_path, size_t out_size);
void    Media_ThumbnailPath(Project *project, const Media *media, int64_t time_ms, int max_width, char *out_path, size_t out_size);
