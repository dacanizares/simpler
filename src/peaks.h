#pragma once
// Waveform peaks of a media's sound, for drawing clips: one byte per 10 ms (the loudest sample of
// the window, 0..255 linear, all channels). Computed once with ffmpeg and cached beside the
// project's other generated files (cache/peaks/<media id>.peaks, a few KB per minute); the cache
// knows the size and time of the file it was made from, so a replaced media file is redone.

#include <stdbool.h>
#include <stdint.h>
#include "media.h"

#define PEAKS_PER_SECOND    100

typedef struct {
    unsigned char   *values;
    int64_t         count;      // values[i] covers [i * 10 ms, (i + 1) * 10 ms)
} Peaks;

void    Peaks_Path(Project *project, const Media *media, char *out, size_t size);
// Decodes the media's sound and writes the peaks file atomically.
bool    Peaks_Build(const char *media_path, const char *peaks_path);
// False when the file is missing, unreadable or made from another version of the media file.
bool    Peaks_Load(const char *peaks_path, const char *media_path, Peaks *out);
void    Peaks_Free(Peaks *peaks);
// Loudest value in [start_ms, end_ms) (0 when outside).
int     Peaks_Max(const Peaks *peaks, int64_t start_ms, int64_t end_ms);
