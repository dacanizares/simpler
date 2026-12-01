#pragma once
// Media library: one INI per source file in <project>/media/.
// The media file itself is never modified, moved or deleted.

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
bool    Media_Thumbnail(Project *project, const Media *media, int64_t time_ms, int max_width, char *out_path, size_t out_size);
void    Media_ThumbnailPath(Project *project, const Media *media, int64_t time_ms, int max_width, char *out_path, size_t out_size);
