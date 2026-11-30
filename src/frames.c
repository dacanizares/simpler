#include "frames.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_CACHE_MAX 64

// > INDEX
static int CompareDouble(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

// Packet timestamps are the presentation timestamps of the frames they decode to; reading them
// needs no decoding, so even long files are indexed quickly. They are sorted because packets
// arrive in decode order.
bool Frame_BuildIndex(const char *path, Frame_Index *index)
{
    *index = (Frame_Index){ 0 };
    Util_CopyString(index->path, sizeof(index->path), path);
    char input[PATH_LEN + 8];
    Ffmpeg_InputArg(input, sizeof(input), path);
    const char *argv[] = {
        Ffprobe_Binary(), "-v", "error", "-select_streams", "v:0",
        "-show_entries", "format=start_time:packet=pts_time", "-of", "default=nw=1", input, NULL
    };
    Ffmpeg_Process process;
    if (!Ffmpeg_Spawn(&process, argv, true, NULL)) return false;
    char *text = Ffmpeg_ReadAll(&process);
    int status = Ffmpeg_Wait(&process);
    if (text == NULL || status != 0) {
        free(text);
        Error_Set("ffprobe could not read frames of '%s'", path);
        return false;
    }

    double start_s = 0;
    int cap = 0;
    for (char *line = strtok(text, "\n"); line != NULL; line = strtok(NULL, "\n")) {
        char *end = NULL;
        if (strncmp(line, "start_time=", 11) == 0) {
            double value = strtod(line + 11, &end);
            if (end != line + 11) start_s = value;
        } else if (strncmp(line, "pts_time=", 9) == 0) {
            double value = strtod(line + 9, &end);
            if (end == line + 9) continue;          // N/A
            ARRAY_RESERVE_ONE(index->pts_ms, index->count, cap);
            index->pts_ms[index->count++] = value * 1000.0;
        }
    }
    free(text);
    if (index->count == 0) {
        Error_Set("'%s' has no video frames", path);
        return false;
    }
    qsort(index->pts_ms, (size_t)index->count, sizeof(double), CompareDouble);
    for (int i = 0; i < index->count; i++) index->pts_ms[i] -= start_s * 1000.0;
    return true;
}

void Frame_FreeIndex(Frame_Index *index)
{
    free(index->pts_ms);
    *index = (Frame_Index){ 0 };
}

int Frame_IndexAt(const Frame_Index *index, double time_ms)
{
    if (index == NULL || index->count == 0) return -1;
    // Half a millisecond of tolerance: player times are rounded to whole milliseconds.
    double t = time_ms + 0.5;
    if (t < index->pts_ms[0]) return 0;
    int low = 0, high = index->count - 1;
    while (low < high) {
        int mid = (low + high + 1) / 2;
        if (index->pts_ms[mid] <= t) low = mid;
        else                         high = mid - 1;
    }
    return low;
}
// < INDEX

// > CACHE
typedef enum { EFrame_Pending, EFrame_Working, EFrame_Ready, EFrame_Failed } EFrame_State;

static struct {
    Frame_Index     items[FRAME_CACHE_MAX];
    int             states[FRAME_CACHE_MAX];
    int             count;
    pthread_mutex_t lock;
    pthread_cond_t  wake;
    pthread_t       thread;
    bool            started;
    bool            quit;
} CACHE = { .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER };

static void *CacheWorkerMain(void *data)
{
    (void)data;
    pthread_mutex_lock(&CACHE.lock);
    while (!CACHE.quit) {
        int job = -1;
        for (int i = 0; i < CACHE.count && job < 0; i++) {
            if (CACHE.states[i] == EFrame_Pending) job = i;
        }
        if (job < 0) {
            pthread_cond_wait(&CACHE.wake, &CACHE.lock);
            continue;
        }
        CACHE.states[job] = EFrame_Working;
        char path[PATH_LEN];
        Util_CopyString(path, sizeof(path), CACHE.items[job].path);
        pthread_mutex_unlock(&CACHE.lock);

        Frame_Index built;
        bool ok = Frame_BuildIndex(path, &built);

        pthread_mutex_lock(&CACHE.lock);
        if (ok) CACHE.items[job] = built;
        CACHE.states[job] = ok ? EFrame_Ready : EFrame_Failed;
    }
    pthread_mutex_unlock(&CACHE.lock);
    return NULL;
}

const Frame_Index *Frame_CacheGet(const char *path, bool *failed)
{
    if (failed != NULL) *failed = false;
    if (path == NULL || path[0] == '\0') {
        if (failed != NULL) *failed = true;
        return NULL;
    }
    pthread_mutex_lock(&CACHE.lock);
    if (!CACHE.started && !CACHE.quit) {
        CACHE.started = pthread_create(&CACHE.thread, NULL, CacheWorkerMain, NULL) == 0;
    }
    int found = -1;
    for (int i = 0; i < CACHE.count && found < 0; i++) {
        if (strcmp(CACHE.items[i].path, path) == 0) found = i;
    }
    if (found < 0 && CACHE.count < FRAME_CACHE_MAX) {
        found = CACHE.count++;
        CACHE.items[found]  = (Frame_Index){ 0 };
        CACHE.states[found] = EFrame_Pending;
        Util_CopyString(CACHE.items[found].path, sizeof(CACHE.items[found].path), path);
        pthread_cond_broadcast(&CACHE.wake);
    }
    const Frame_Index *result = found >= 0 && CACHE.states[found] == EFrame_Ready ? &CACHE.items[found] : NULL;
    if (failed != NULL) *failed = found < 0 || CACHE.states[found] == EFrame_Failed;
    pthread_mutex_unlock(&CACHE.lock);
    return result;
}

void Frame_CacheShutdown(void)
{
    pthread_mutex_lock(&CACHE.lock);
    CACHE.quit = true;
    bool started = CACHE.started;
    pthread_cond_broadcast(&CACHE.wake);
    pthread_mutex_unlock(&CACHE.lock);
    if (started) pthread_join(CACHE.thread, NULL);
    for (int i = 0; i < CACHE.count; i++) {
        if (CACHE.states[i] == EFrame_Ready) Frame_FreeIndex(&CACHE.items[i]);
    }
    CACHE.count   = 0;
    CACHE.started = false;
}
// < CACHE

// > INFO
bool Frame_Describe(Project *project, ESource type, const char *id, int64_t player_ms, const Frame_Index *index, Frame_Info *info)
{
    *info = (Frame_Info){ .source_type = type, .player_ms = player_ms, .frame_index = -1, .entry = -1 };
    Util_CopyString(info->source_id, sizeof(info->source_id), id);
    Source_Position position;
    if (!Source_Resolve(project, type, id, player_ms, &position)) return false;
    if (position.media == NULL) {
        Error_Set("no media at %lld ms of %s '%s'", (long long)player_ms, Source_Name(type), id);
        return false;
    }
    Media *media = position.media;
    Util_CopyString(info->media_id, sizeof(info->media_id), media->id);
    Util_CopyString(info->file, sizeof(info->file), media->file);
    Util_CopyString(info->fps, sizeof(info->fps), media->fps);
    info->width     = media->width;
    info->height    = media->height;
    info->source_ms = position.source_ms;
    info->entry     = position.entry;
    if (position.block != NULL) Util_CopyString(info->block_id, sizeof(info->block_id), position.block->id);

    bool matches = index != NULL && strcmp(index->path, media->path) == 0;
    int frame = matches ? Frame_IndexAt(index, (double)position.source_ms) : -1;
    if (frame >= 0) {
        info->exact       = true;
        info->frame_index = frame;
        info->pts_ms      = index->pts_ms[frame];
    }
    return true;
}

char *Frame_FormatInfo(const Frame_Info *info)
{
    char text[4096];
    size_t used = 0;
    #define APPEND(...) used += (size_t)snprintf(text + used, used < sizeof(text) ? sizeof(text) - used : 0, __VA_ARGS__)
    APPEND("[frame]\n");
    APPEND("media=%s\n", info->media_id);
    APPEND("file=%s\n", info->file);
    if (info->exact) {
        APPEND("timestamp_ms=%lld\n", (long long)llround(info->pts_ms));
        APPEND("pts_time=%.6f\n", info->pts_ms / 1000.0);
        APPEND("frame_index=%d\n", info->frame_index);
        APPEND("frame_index_exact=true\n");
    } else {
        APPEND("timestamp_ms=%lld\n", (long long)info->source_ms);
        APPEND("frame_index=unknown\n");
        APPEND("frame_index_exact=false\n");
    }
    APPEND("requested_ms=%lld\n", (long long)info->source_ms);
    APPEND("fps=%s\n", info->fps);
    APPEND("width=%d\n", info->width);
    APPEND("height=%d\n", info->height);
    if (info->source_type != ESource_Media) {
        APPEND("\n[source]\n");
        APPEND("type=%s\n", Source_Name(info->source_type));
        APPEND("id=%s\n", info->source_id);
        APPEND("%s_ms=%lld\n", Source_Name(info->source_type), (long long)info->player_ms);
        if (info->block_id[0]) APPEND("block=%s\n", info->block_id);
        if (info->entry >= 0)  APPEND("entry=%d\n", info->entry + 1);
    }
    #undef APPEND
    return Util_StringDup(text);
}
// < INFO
