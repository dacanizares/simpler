#include "peaks.h"
#include "ffmpeg.h"
#include "project.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// File: one text line "VPEAKS1 <media size> <media mtime> <count>\n", then `count` bytes.
#define PEAKS_RATE      8000    // Decoding rate: enough to find the loudest point of 10 ms
#define PEAKS_WINDOW    (PEAKS_RATE / PEAKS_PER_SECOND)

void Peaks_Path(Project *project, const Media *media, char *out, size_t size)
{
    char relative[PATH_LEN];
    snprintf(relative, sizeof(relative), "cache/peaks/%s.peaks", media->id);
    Project_Path(project, relative, out, size);
}

static bool FileStamp(const char *path, long long *size, long long *mtime)
{
    struct stat info;
    if (stat(path, &info) != 0) return false;
    *size  = (long long)info.st_size;
    *mtime = (long long)info.st_mtime;
    return true;
}

bool Peaks_Build(const char *media_path, const char *peaks_path)
{
    long long size = 0, mtime = 0;
    if (!FileStamp(media_path, &size, &mtime)) { Error_Set("cannot read '%s': %s", media_path, strerror(errno)); return false; }

    // Every channel at its loudest: the source is decoded as is and the peak taken over channels.
    char input[PATH_LEN + 8], rate[16];
    Ffmpeg_InputArg(input, sizeof(input), media_path);
    snprintf(rate, sizeof(rate), "%d", PEAKS_RATE);
    const char *argv[] = {
        Ffmpeg_Binary(), "-nostdin", "-v", "error", "-i", input, "-vn", "-sn", "-ac", "2", "-ar", rate,
        "-f", "s16le", "pipe:1", NULL
    };
    Ffmpeg_Process process;
    if (!Ffmpeg_Spawn(&process, argv, true, NULL)) return false;

    unsigned char *values = NULL;
    int64_t count = 0, cap = 0;
    int window_peak = 0, in_window = 0;
    short buffer[4096];
    size_t pending = 0;     // Bytes of an incomplete sample kept from the last read
    unsigned char *bytes = (unsigned char *)buffer;
    for (;;) {
        ssize_t got = read(process.out_fd, bytes + pending, sizeof(buffer) - pending);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        size_t total = pending + (size_t)got;
        size_t frames = total / 4;
        for (size_t f = 0; f < frames; f++) {
            int left = abs((int)buffer[f * 2]), right = abs((int)buffer[f * 2 + 1]);
            int peak = left > right ? left : right;
            if (peak > window_peak) window_peak = peak;
            if (++in_window == PEAKS_WINDOW) {
                ARRAY_RESERVE_ONE(values, count, cap);
                values[count++] = (unsigned char)(window_peak >= 32767 ? 255 : window_peak * 256 / 32768);
                window_peak = in_window = 0;
            }
        }
        pending = total - frames * 4;
        memmove(bytes, bytes + frames * 4, pending);
    }
    if (in_window > 0) {
        ARRAY_RESERVE_ONE(values, count, cap);
        values[count++] = (unsigned char)(window_peak * 256 / 32768);
    }
    int status = Ffmpeg_Wait(&process);
    if (status != 0) {
        free(values);
        Error_Set("ffmpeg could not decode the sound of '%s'", media_path);
        return false;
    }

    char header[128];
    int header_length = snprintf(header, sizeof(header), "VPEAKS1 %lld %lld %lld\n", size, mtime, (long long)count);
    char *file = malloc((size_t)header_length + (size_t)count + 1);
    memcpy(file, header, (size_t)header_length);
    if (count > 0) memcpy(file + header_length, values, (size_t)count);
    free(values);
    char dir[PATH_LEN];
    Util_DirName(dir, sizeof(dir), peaks_path);
    bool ok = Util_MakeDirs(dir) && Util_WriteFileAtomic(peaks_path, file, (size_t)header_length + (size_t)count);
    free(file);
    return ok;
}

bool Peaks_Load(const char *peaks_path, const char *media_path, Peaks *out)
{
    *out = (Peaks){ 0 };
    long long size = 0, mtime = 0;
    if (!FileStamp(media_path, &size, &mtime)) return false;
    size_t length = 0;
    char *file = Util_ReadFile(peaks_path, &length);
    if (file == NULL) return false;
    long long file_size = 0, file_mtime = 0, count = 0;
    int header_length = 0;
    bool ok = sscanf(file, "VPEAKS1 %lld %lld %lld\n%n", &file_size, &file_mtime, &count, &header_length) == 3 &&
              header_length > 0 && file_size == size && file_mtime == mtime && count >= 0 &&
              (size_t)header_length + (size_t)count <= length;
    if (ok) {
        out->values = malloc((size_t)(count > 0 ? count : 1));
        memcpy(out->values, file + header_length, (size_t)count);
        out->count = count;
    }
    free(file);
    return ok;
}

void Peaks_Free(Peaks *peaks)
{
    free(peaks->values);
    *peaks = (Peaks){ 0 };
}

int Peaks_Max(const Peaks *peaks, int64_t start_ms, int64_t end_ms)
{
    int64_t first = start_ms / (1000 / PEAKS_PER_SECOND), last = (end_ms + 9) / (1000 / PEAKS_PER_SECOND);
    if (first < 0) first = 0;
    if (last > peaks->count) last = peaks->count;
    int peak = 0;
    for (int64_t i = first; i < last; i++) if (peaks->values[i] > peak) peak = peaks->values[i];
    return peak;
}
