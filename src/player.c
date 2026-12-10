#include "player.h"

#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <raylib.h>

#define VIDEO_RING          6                                   // Decoded frames buffered ahead
#define AUDIO_RING_BYTES    (PLAYER_SAMPLE_RATE * 4 / 2)        // 0.5 s of s16 stereo
#define AUDIO_FRAME_BYTES   (PLAYER_CHANNELS * 2)
#define AUDIO_START_BYTES   (PLAYER_SAMPLE_RATE * 4 / 10)       // Buffer 100 ms before the clock starts
#define AUDIO_CHUNK_FRAMES  1024

typedef struct {
    unsigned char   *pixels;
    double          time_ms;            // Player time (position in the source)
    double          stream_ms;          // Output clock time since the decoders started
} VideoSlot;

// One run of the decoders over [from_ms, to_ms) of player time. Pass 0 starts at the seek
// position; with A/B repeat every later pass is [A, B). Stream time keeps increasing across
// passes, so the clock never jumps and audio/video stay aligned for any number of loops.
typedef struct {
    int64_t from_ms;
    int64_t to_ms;
    double  stream_start_ms;
} Pass;

// Frames and audio of one whole pass over A..B (see Player_SetCacheLimit). Filled by the decoder
// threads (video and audio parts each by its own thread); set up and dropped by the main thread
// only while they are stopped. `*_complete` is written under the player lock.
typedef struct {
    bool            active;             // Memory reserved for [a_ms, b_ms) at `speed`
    int64_t         a_ms;
    int64_t         b_ms;
    double          speed;
    size_t          reserved;           // Bytes counted in CACHE_USED

    int             frame_count;        // Frames of one pass
    unsigned char   *pixels;            // frame_count * frame_bytes
    double          *times;             // Player time of each frame
    bool            video_complete;

    unsigned char   *audio;             // s16 stereo of one pass from A
    size_t          audio_size;
    size_t          audio_cap;
    bool            audio_complete;
} LoopCache;

struct Player {
    // Source
    Ffmpeg_Segment  *segments;
    int64_t         *segment_starts;    // Player time where each segment begins
    int             segment_count;
    int64_t         duration_ms;
    Player_Config   config;
    size_t          frame_bytes;
    bool            decode_audio;

    // Settings (main thread)
    double          speed;
    bool            loop_enabled;
    int64_t         loop_a_ms;
    int64_t         loop_b_ms;

    // Snapshot of the settings the running decoder threads use
    int64_t         thread_start_ms;
    double          thread_speed;
    bool            thread_loop;
    int64_t         thread_a_ms;
    int64_t         thread_b_ms;

    // Shared state (guarded by lock)
    pthread_mutex_t lock;
    pthread_cond_t  changed;
    bool            stop_threads;
    bool            threads_running;
    pthread_t       video_thread;
    pthread_t       audio_thread;
    pid_t           video_pid;
    pid_t           audio_pid;

    VideoSlot       video[VIDEO_RING];
    int             video_head;
    int             video_count;
    bool            video_done;

    unsigned char   *audio;
    size_t          audio_head;
    size_t          audio_count;
    bool            audio_done;
    float           volume;
    float           mix_gain;
    bool            muted;

    // Playback clock (stream time)
    bool            playing;
    bool            clock_started;      // Waits for buffers before the clock runs
    int64_t         audio_frames_played;
    double          wall_clock_ms;
    double          wall_last;
    bool            needs_resync;       // Frame stepping moved video away from audio
    bool            want_first_frame;
    int             pending_steps;      // Forward steps waiting for decoded frames (after a seek)
    int64_t         position_ms;

    // Presented frame (main thread only)
    unsigned char   *current;
    double          current_time_ms;
    double          current_stream_ms;
    bool            has_current;

    AudioStream     stream;
    bool            stream_ready;
    int             audio_slot;

    bool            cache_wanted;       // Repeat is on for the running threads
    LoopCache       cache;
};

// > AUDIO SLOTS
// raylib audio stream callbacks receive no user pointer. A fixed table of small callbacks, one
// per slot, routes each stream to its own player, so every player has an independent stream.
static Player           *AUDIO_SLOTS[PLAYER_MAX_AUDIO];
static pthread_mutex_t  AUDIO_SLOTS_LOCK = PTHREAD_MUTEX_INITIALIZER;

static void SlotCallback(int slot, void *buffer, unsigned int frames)
{
    Player *player = AUDIO_SLOTS[slot];
    if (player != NULL) Player_MixAudio(player, buffer, frames);
    else memset(buffer, 0, (size_t)frames * AUDIO_FRAME_BYTES);
}

#define SLOT_CALLBACK(n) static void SlotCallback##n(void *buffer, unsigned int frames) { SlotCallback(n, buffer, frames); }
SLOT_CALLBACK(0)  SLOT_CALLBACK(1)  SLOT_CALLBACK(2)  SLOT_CALLBACK(3)
SLOT_CALLBACK(4)  SLOT_CALLBACK(5)  SLOT_CALLBACK(6)  SLOT_CALLBACK(7)
SLOT_CALLBACK(8)  SLOT_CALLBACK(9)  SLOT_CALLBACK(10) SLOT_CALLBACK(11)
SLOT_CALLBACK(12) SLOT_CALLBACK(13) SLOT_CALLBACK(14) SLOT_CALLBACK(15)

static AudioCallback SLOT_CALLBACKS[PLAYER_MAX_AUDIO] = {
    SlotCallback0,  SlotCallback1,  SlotCallback2,  SlotCallback3,
    SlotCallback4,  SlotCallback5,  SlotCallback6,  SlotCallback7,
    SlotCallback8,  SlotCallback9,  SlotCallback10, SlotCallback11,
    SlotCallback12, SlotCallback13, SlotCallback14, SlotCallback15,
};

static int ClaimAudioSlot(Player *player)
{
    pthread_mutex_lock(&AUDIO_SLOTS_LOCK);
    int slot = -1;
    for (int i = 0; i < PLAYER_MAX_AUDIO && slot < 0; i++) {
        if (AUDIO_SLOTS[i] == NULL) {
            AUDIO_SLOTS[i] = player;
            slot = i;
        }
    }
    pthread_mutex_unlock(&AUDIO_SLOTS_LOCK);
    return slot;
}

static void ReleaseAudioSlot(int slot)
{
    if (slot < 0) return;
    pthread_mutex_lock(&AUDIO_SLOTS_LOCK);
    AUDIO_SLOTS[slot] = NULL;
    pthread_mutex_unlock(&AUDIO_SLOTS_LOCK);
}
// < AUDIO SLOTS

// > LOOP CACHE BUDGET
static pthread_mutex_t  CACHE_LOCK  = PTHREAD_MUTEX_INITIALIZER;
static size_t           CACHE_LIMIT = 0;
static size_t           CACHE_USED  = 0;

static bool CacheReserve(size_t bytes)
{
    pthread_mutex_lock(&CACHE_LOCK);
    bool fits = CACHE_USED + bytes <= CACHE_LIMIT;
    if (fits) CACHE_USED += bytes;
    pthread_mutex_unlock(&CACHE_LOCK);
    return fits;
}

static void CacheRelease(size_t bytes)
{
    pthread_mutex_lock(&CACHE_LOCK);
    CACHE_USED = CACHE_USED > bytes ? CACHE_USED - bytes : 0;
    pthread_mutex_unlock(&CACHE_LOCK);
}

void Player_SetCacheLimit(size_t bytes)
{
    pthread_mutex_lock(&CACHE_LOCK);
    CACHE_LIMIT = bytes;
    pthread_mutex_unlock(&CACHE_LOCK);
}

size_t Player_CacheLimit(void)
{
    pthread_mutex_lock(&CACHE_LOCK);
    size_t limit = CACHE_LIMIT;
    pthread_mutex_unlock(&CACHE_LOCK);
    return limit;
}

size_t Player_CacheUsed(void)
{
    pthread_mutex_lock(&CACHE_LOCK);
    size_t used = CACHE_USED;
    pthread_mutex_unlock(&CACHE_LOCK);
    return used;
}
// < LOOP CACHE BUDGET

// > HELPERS
static int SegmentAt(const Player *player, int64_t time_ms)
{
    for (int i = 0; i < player->segment_count; i++) {
        int64_t end = player->segment_starts[i] + (player->segments[i].end_ms - player->segments[i].start_ms);
        if (time_ms < end) return i;
    }
    return player->segment_count;
}

static void SecondsArg(char *out, size_t size, double ms)
{
    snprintf(out, size, "%.3f", ms / 1000.0);
}

static void FillBlack(unsigned char *pixels, size_t bytes)
{
    for (size_t i = 0; i < bytes; i += 4) {
        pixels[i] = 0; pixels[i + 1] = 0; pixels[i + 2] = 0; pixels[i + 3] = 255;
    }
}

static bool ShouldStop(Player *player)
{
    pthread_mutex_lock(&player->lock);
    bool stop = player->stop_threads;
    pthread_mutex_unlock(&player->lock);
    return stop;
}

// Registers the decoder pid so a seek can kill it while the thread is blocked in read().
static bool TrackProcess(Player *player, pid_t *slot, Ffmpeg_Process *process)
{
    pthread_mutex_lock(&player->lock);
    bool stop = player->stop_threads;
    if (!stop) *slot = process->pid;
    pthread_mutex_unlock(&player->lock);
    if (stop) Ffmpeg_Kill(process);
    return !stop;
}

static void ForgetProcess(Player *player, pid_t *slot, Ffmpeg_Process *process)
{
    pthread_mutex_lock(&player->lock);
    *slot = 0;
    pthread_mutex_unlock(&player->lock);
    Ffmpeg_Kill(process);
}

static bool NextPass(const Player *player, int index, const Pass *previous, Pass *out)
{
    if (index == 0) {
        bool before_b   = player->thread_loop && player->thread_start_ms < player->thread_b_ms;
        out->from_ms    = player->thread_start_ms;
        out->to_ms      = before_b ? player->thread_b_ms : player->duration_ms;
        out->stream_start_ms = 0;
        return out->to_ms > out->from_ms || player->thread_loop;
    }
    if (!player->thread_loop) return false;
    out->stream_start_ms = previous->stream_start_ms + (double)(previous->to_ms - previous->from_ms) / player->thread_speed;
    out->from_ms         = player->thread_a_ms;
    out->to_ms           = player->thread_b_ms;
    return true;
}

// Piece of segment `index` inside the pass, in player time. False when they do not overlap.
static bool PassPiece(const Player *player, const Pass *pass, int index, int64_t *from, int64_t *to)
{
    int64_t start = player->segment_starts[index];
    int64_t end   = start + (player->segments[index].end_ms - player->segments[index].start_ms);
    *from = pass->from_ms > start ? pass->from_ms : start;
    *to   = pass->to_ms < end ? pass->to_ms : end;
    return *to > *from;
}
// < HELPERS

// > VIDEO THREAD
static bool SpawnVideoDecoder(Player *player, const Ffmpeg_Segment *segment, int64_t offset_ms, int64_t length_ms, Ffmpeg_Process *process)
{
    char input[PATH_LEN + 8], seek[32], duration[32], filter[256], fps[32];
    Ffmpeg_InputArg(input, sizeof(input), segment->path);
    SecondsArg(seek, sizeof(seek), (double)(segment->start_ms + offset_ms));
    SecondsArg(duration, sizeof(duration), (double)length_ms);
    snprintf(fps, sizeof(fps), "%.6f", player->config.fps);
    snprintf(filter, sizeof(filter),
        "fps=%s,scale=%d:%d:force_original_aspect_ratio=decrease:flags=lanczos,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black,format=rgba",
        fps, player->config.width, player->config.height, player->config.width, player->config.height);
    const char *argv[] = {
        Ffmpeg_Binary(), "-nostdin", "-v", "error", "-ss", seek, "-t", duration, "-i", input,
        "-an", "-sn", "-vf", filter, "-f", "rawvideo", "-pix_fmt", "rgba", "pipe:1", NULL
    };
    return Ffmpeg_Spawn(process, argv, true, NULL);
}

// Returns a free slot to decode into, or NULL when asked to stop.
static VideoSlot *WaitForVideoSlot(Player *player)
{
    pthread_mutex_lock(&player->lock);
    while (!player->stop_threads && player->video_count >= VIDEO_RING) pthread_cond_wait(&player->changed, &player->lock);
    VideoSlot *slot = NULL;
    if (!player->stop_threads) slot = &player->video[(player->video_head + player->video_count) % VIDEO_RING];
    pthread_mutex_unlock(&player->lock);
    return slot;
}

static void CommitVideoSlot(Player *player)
{
    pthread_mutex_lock(&player->lock);
    player->video_count++;
    pthread_cond_broadcast(&player->changed);
    pthread_mutex_unlock(&player->lock);
}

// A pass inside A..B served from the loop cache: from the first stored frame at or after the
// pass start. Returns false when asked to stop.
static bool ReplayVideoPass(Player *player, const Pass *pass)
{
    const LoopCache *cache = &player->cache;
    double frame_ms = 1000.0 / player->config.fps;
    int first = 0;
    while (first < cache->frame_count && cache->times[first] < (double)pass->from_ms - frame_ms * 0.5) first++;
    for (int k = first; k < cache->frame_count; k++) {
        VideoSlot *slot = WaitForVideoSlot(player);
        if (slot == NULL) return false;
        memcpy(slot->pixels, cache->pixels + (size_t)k * player->frame_bytes, player->frame_bytes);
        slot->time_ms   = cache->times[k];
        slot->stream_ms = pass->stream_start_ms + (slot->time_ms - (double)pass->from_ms) / player->thread_speed;
        if (slot->stream_ms < pass->stream_start_ms) slot->stream_ms = pass->stream_start_ms;
        CommitVideoSlot(player);
    }
    return true;
}

static bool CacheVideoReady(Player *player)
{
    pthread_mutex_lock(&player->lock);
    bool ready = player->cache.active && player->cache.video_complete;
    pthread_mutex_unlock(&player->lock);
    return ready;
}

// Decodes one pass (or replays it from the loop cache). A whole pass from A, with the cache
// reserved, stores every frame it decodes. Returns false when asked to stop.
static bool DecodeVideoPass(Player *player, const Pass *pass)
{
    double frame_ms = 1000.0 / player->config.fps;
    LoopCache *cache = &player->cache;
    bool inside = cache->active && pass->from_ms >= cache->a_ms && pass->to_ms == cache->b_ms;
    if (inside && CacheVideoReady(player)) return ReplayVideoPass(player, pass);
    bool record = inside && pass->from_ms == cache->a_ms;
    int stored = 0;
    for (int index = SegmentAt(player, pass->from_ms); index < player->segment_count; index++) {
        int64_t from = 0, to = 0;
        if (player->segment_starts[index] >= pass->to_ms) break;
        if (!PassPiece(player, pass, index, &from, &to)) continue;
        const Ffmpeg_Segment *segment = &player->segments[index];
        int frame_count = (int)ceil((double)(to - from) / frame_ms - 1e-6);

        Ffmpeg_Process process = { -1, -1 };
        bool decoding = segment->has_video && SpawnVideoDecoder(player, segment, from - player->segment_starts[index], to - from, &process);
        if (decoding && !TrackProcess(player, &player->video_pid, &process)) return false;

        bool stopped = false;
        for (int n = 0; n < frame_count && !stopped; n++) {
            VideoSlot *slot = WaitForVideoSlot(player);
            if (slot == NULL) { stopped = true; break; }
            if (decoding && !Ffmpeg_ReadExact(&process, slot->pixels, player->frame_bytes)) decoding = false;
            if (!decoding) FillBlack(slot->pixels, player->frame_bytes);
            slot->time_ms   = (double)from + n * frame_ms;
            slot->stream_ms = pass->stream_start_ms + (slot->time_ms - (double)pass->from_ms) / player->thread_speed;
            if (record && stored < cache->frame_count) {
                memcpy(cache->pixels + (size_t)stored * player->frame_bytes, slot->pixels, player->frame_bytes);
                cache->times[stored++] = slot->time_ms;
            }
            CommitVideoSlot(player);
        }
        if (process.pid > 0) ForgetProcess(player, &player->video_pid, &process);
        if (stopped || ShouldStop(player)) return false;
    }
    if (record && stored == cache->frame_count) {
        pthread_mutex_lock(&player->lock);
        cache->video_complete = true;
        pthread_mutex_unlock(&player->lock);
    }
    return true;
}

static void *VideoThreadMain(void *data)
{
    Player *player = data;
    Pass pass = { 0 }, previous = { 0 };
    for (int index = 0; NextPass(player, index, &previous, &pass); index++) {
        if (ShouldStop(player) || !DecodeVideoPass(player, &pass)) break;
        previous = pass;
    }
    pthread_mutex_lock(&player->lock);
    player->video_done = true;
    pthread_cond_broadcast(&player->changed);
    pthread_mutex_unlock(&player->lock);
    return NULL;
}
// < VIDEO THREAD

// > AUDIO THREAD
// atempo accepts 0.5..2 per instance: chain several for 0.25 or 4.
static void TempoFilter(char *out, size_t size, double speed)
{
    out[0] = '\0';
    size_t used = 0;
    while (speed > 2.0 + 1e-9)  { used += (size_t)snprintf(out + used, size - used, "atempo=2,");   speed /= 2.0; }
    while (speed < 0.5 - 1e-9)  { used += (size_t)snprintf(out + used, size - used, "atempo=0.5,"); speed /= 0.5; }
    snprintf(out + used, size - used, "atempo=%.6f", speed);
}

static bool SpawnAudioDecoder(const Ffmpeg_Segment *segment, int64_t offset_ms, int64_t length_ms, double speed, Ffmpeg_Process *process)
{
    char input[PATH_LEN + 8], seek[32], duration[32], rate[16], channels[8], tempo[128], envelope[256], filters[512];
    Ffmpeg_InputArg(input, sizeof(input), segment->path);
    SecondsArg(seek, sizeof(seek), (double)(segment->start_ms + offset_ms));
    SecondsArg(duration, sizeof(duration), (double)length_ms);
    snprintf(rate, sizeof(rate), "%d", PLAYER_SAMPLE_RATE);
    snprintf(channels, sizeof(channels), "%d", PLAYER_CHANNELS);
    TempoFilter(tempo, sizeof(tempo), speed);
    // The clip envelope works in source time, so it goes before the tempo change.
    Ffmpeg_EnvelopeFilter(segment, offset_ms, envelope, sizeof(envelope));
    bool normal_speed = fabs(speed - 1.0) < 1e-9;
    // The envelope starts with the mono upmix (full level on both sides) itself.
    if (envelope[0] != '\0') snprintf(filters, sizeof(filters), "asetpts=PTS-STARTPTS,%s%s%s", envelope, normal_speed ? "" : ",", normal_speed ? "" : tempo);
    else                      snprintf(filters, sizeof(filters), "%s%s", Ffmpeg_MonoUpmix(segment), normal_speed ? "" : tempo);
    size_t length = strlen(filters);
    if (length > 0 && filters[length - 1] == ',') filters[length - 1] = '\0';     // Upmix alone
    if (filters[0] == '\0') {
        const char *argv[] = {
            Ffmpeg_Binary(), "-nostdin", "-v", "error", "-ss", seek, "-t", duration, "-i", input,
            "-vn", "-sn", "-ac", channels, "-ar", rate, "-f", "s16le", "pipe:1", NULL
        };
        return Ffmpeg_Spawn(process, argv, true, NULL);
    }
    const char *argv[] = {
        Ffmpeg_Binary(), "-nostdin", "-v", "error", "-ss", seek, "-t", duration, "-i", input,
        "-vn", "-sn", "-af", filters, "-ac", channels, "-ar", rate, "-f", "s16le", "pipe:1", NULL
    };
    return Ffmpeg_Spawn(process, argv, true, NULL);
}

// Copies bytes into the ring, waiting for space. Returns false when asked to stop.
static bool PushAudio(Player *player, const unsigned char *bytes, size_t size)
{
    while (size > 0) {
        pthread_mutex_lock(&player->lock);
        while (!player->stop_threads && player->audio_count >= AUDIO_RING_BYTES) pthread_cond_wait(&player->changed, &player->lock);
        if (player->stop_threads) {
            pthread_mutex_unlock(&player->lock);
            return false;
        }
        size_t space = AUDIO_RING_BYTES - player->audio_count;
        size_t take  = size < space ? size : space;
        for (size_t i = 0; i < take; i++) {
            player->audio[(player->audio_head + player->audio_count + i) % AUDIO_RING_BYTES] = bytes[i];
        }
        player->audio_count += take;
        pthread_cond_broadcast(&player->changed);
        pthread_mutex_unlock(&player->lock);
        bytes += take;
        size  -= take;
    }
    return true;
}

static bool CacheAudioReady(Player *player)
{
    pthread_mutex_lock(&player->lock);
    bool ready = player->cache.active && player->cache.audio_complete;
    pthread_mutex_unlock(&player->lock);
    return ready;
}

// A pass inside A..B from the loop cache: the samples from the pass start, exactly as many as
// the pass needs in stream time (silence past what was stored).
static bool ReplayAudioPass(Player *player, const Pass *pass, int64_t *produced_frames)
{
    const LoopCache *cache = &player->cache;
    double end_stream_ms = pass->stream_start_ms + (double)(pass->to_ms - pass->from_ms) / player->thread_speed;
    int64_t target       = llround(end_stream_ms * PLAYER_SAMPLE_RATE / 1000.0);
    size_t total         = (size_t)((target - *produced_frames) * AUDIO_FRAME_BYTES);
    *produced_frames     = target;
    size_t offset = (size_t)llround((double)(pass->from_ms - cache->a_ms) / player->thread_speed * PLAYER_SAMPLE_RATE / 1000.0) * AUDIO_FRAME_BYTES;
    size_t have   = offset < cache->audio_size ? cache->audio_size - offset : 0;
    size_t take   = have < total ? have : total;
    if (take > 0 && !PushAudio(player, cache->audio + offset, take)) return false;
    unsigned char silence[AUDIO_CHUNK_FRAMES * AUDIO_FRAME_BYTES] = { 0 };
    for (size_t left = total - take; left > 0; ) {
        size_t chunk = left < sizeof(silence) ? left : sizeof(silence);
        if (!PushAudio(player, silence, chunk)) return false;
        left -= chunk;
    }
    return true;
}

// Every piece produces exactly the samples that bring the total to its end in stream time
// (computed from the cumulative position, never from per-piece rounding), so audio cannot drift
// from video, however many segments or loop passes are played.
static bool DecodeAudioPass(Player *player, const Pass *pass, int64_t *produced_frames)
{
    unsigned char chunk[AUDIO_CHUNK_FRAMES * AUDIO_FRAME_BYTES];
    LoopCache *cache = &player->cache;
    bool inside = cache->active && pass->from_ms >= cache->a_ms && pass->to_ms == cache->b_ms;
    if (inside && CacheAudioReady(player)) return ReplayAudioPass(player, pass, produced_frames);
    bool record = inside && pass->from_ms == cache->a_ms;
    if (record) cache->audio_size = 0;
    for (int index = SegmentAt(player, pass->from_ms); index < player->segment_count; index++) {
        int64_t from = 0, to = 0;
        if (player->segment_starts[index] >= pass->to_ms) break;
        if (!PassPiece(player, pass, index, &from, &to)) continue;
        const Ffmpeg_Segment *segment = &player->segments[index];
        double end_stream_ms = pass->stream_start_ms + (double)(to - pass->from_ms) / player->thread_speed;
        int64_t target       = llround(end_stream_ms * PLAYER_SAMPLE_RATE / 1000.0);
        int64_t total_bytes  = (target - *produced_frames) * AUDIO_FRAME_BYTES;
        *produced_frames     = target;

        Ffmpeg_Process process = { -1, -1 };
        bool decoding = segment->has_audio &&
                        SpawnAudioDecoder(segment, from - player->segment_starts[index], to - from, player->thread_speed, &process);
        if (decoding && !TrackProcess(player, &player->audio_pid, &process)) return false;

        bool stopped = false;
        while (total_bytes > 0 && !stopped) {
            size_t want = total_bytes < (int64_t)sizeof(chunk) ? (size_t)total_bytes : sizeof(chunk);
            size_t got  = 0;
            if (decoding) {
                while (got < want) {
                    ssize_t n = read(process.out_fd, chunk + got, want - got);
                    if (n <= 0) { decoding = false; break; }
                    got += (size_t)n;
                }
                got -= got % AUDIO_FRAME_BYTES;
            }
            if (got == 0) { memset(chunk, 0, want); got = want; }
            if (record) {
                size_t room = cache->audio_cap - cache->audio_size;
                size_t keep = got < room ? got : room;
                memcpy(cache->audio + cache->audio_size, chunk, keep);
                cache->audio_size += keep;
            }
            stopped = !PushAudio(player, chunk, got);
            total_bytes -= (int64_t)got;
        }
        if (process.pid > 0) ForgetProcess(player, &player->audio_pid, &process);
        if (stopped) return false;
    }
    if (record) {
        pthread_mutex_lock(&player->lock);
        cache->audio_complete = true;
        pthread_mutex_unlock(&player->lock);
    }
    return true;
}

static void *AudioThreadMain(void *data)
{
    Player *player = data;
    int64_t produced = 0;
    Pass pass = { 0 }, previous = { 0 };
    for (int index = 0; NextPass(player, index, &previous, &pass); index++) {
        if (ShouldStop(player) || !DecodeAudioPass(player, &pass, &produced)) break;
        previous = pass;
    }
    pthread_mutex_lock(&player->lock);
    player->audio_done = true;
    pthread_cond_broadcast(&player->changed);
    pthread_mutex_unlock(&player->lock);
    return NULL;
}

void Player_MixAudio(Player *player, short *out, unsigned int frames)
{
    size_t bytes = (size_t)frames * AUDIO_FRAME_BYTES;
    unsigned char *dst = (unsigned char *)out;
    memset(dst, 0, bytes);

    pthread_mutex_lock(&player->lock);
    if (player->playing && player->clock_started) {
        size_t take  = player->audio_count < bytes ? player->audio_count : bytes;
        take        -= take % AUDIO_FRAME_BYTES;
        size_t first = AUDIO_RING_BYTES - player->audio_head;
        if (first > take) first = take;
        memcpy(dst, player->audio + player->audio_head, first);
        memcpy(dst + first, player->audio, take - first);
        player->audio_head  = (player->audio_head + take) % AUDIO_RING_BYTES;
        player->audio_count -= take;
        // After the last segment, keep the clock running on silence.
        size_t counted = player->audio_done ? bytes : take;
        player->audio_frames_played += (int64_t)(counted / AUDIO_FRAME_BYTES);
        pthread_cond_broadcast(&player->changed);
    }
    float gain = player->muted ? 0.0f : player->volume * player->mix_gain;
    pthread_mutex_unlock(&player->lock);

    if (gain == 1.0f) return;
    for (size_t i = 0; i < (size_t)frames * PLAYER_CHANNELS; i++) {
        float sample = (float)out[i] * gain;
        if (sample > 32767.0f)  sample = 32767.0f;
        if (sample < -32768.0f) sample = -32768.0f;
        out[i] = (short)sample;
    }
}
// < AUDIO THREAD

// > THREAD CONTROL
static void StopThreads(Player *player)
{
    if (!player->threads_running) return;
    pthread_mutex_lock(&player->lock);
    player->stop_threads = true;
    if (player->video_pid > 0) kill(player->video_pid, SIGKILL);
    if (player->audio_pid > 0) kill(player->audio_pid, SIGKILL);
    pthread_cond_broadcast(&player->changed);
    pthread_mutex_unlock(&player->lock);

    pthread_join(player->video_thread, NULL);
    if (player->decode_audio) pthread_join(player->audio_thread, NULL);
    player->threads_running = false;
    player->stop_threads    = false;
}

static bool LoopValid(const Player *player, int64_t a_ms, int64_t b_ms)
{
    double frame_ms = 1000.0 / (player->config.fps > 0 ? player->config.fps : 30.0);
    return a_ms >= 0 && b_ms <= player->duration_ms && (double)(b_ms - a_ms) >= frame_ms;
}

// Frames a whole pass over [a_ms, b_ms) produces (as DecodeVideoPass counts them).
static int PassFrameCount(const Player *player, int64_t a_ms, int64_t b_ms)
{
    double frame_ms = 1000.0 / player->config.fps;
    Pass pass = { a_ms, b_ms, 0 };
    int count = 0;
    for (int index = SegmentAt(player, a_ms); index < player->segment_count; index++) {
        int64_t from = 0, to = 0;
        if (player->segment_starts[index] >= b_ms) break;
        if (PassPiece(player, &pass, index, &from, &to)) count += (int)ceil((double)(to - from) / frame_ms - 1e-6);
    }
    return count;
}

static void DropCache(Player *player)
{
    LoopCache *cache = &player->cache;
    if (cache->reserved > 0) CacheRelease(cache->reserved);
    free(cache->pixels);
    free(cache->times);
    free(cache->audio);
    memset(cache, 0, sizeof(*cache));
}

// Threads stopped: keeps the cache of the same range and speed, otherwise drops it and, with
// repeat on, reserves one for the new range when it fits in what the limit leaves.
static void PrepareCache(Player *player)
{
    LoopCache *cache = &player->cache;
    bool same = cache->active && cache->a_ms == player->thread_a_ms && cache->b_ms == player->thread_b_ms &&
                fabs(cache->speed - player->thread_speed) < 1e-9;
    if (same && Player_CacheUsed() <= Player_CacheLimit()) return;
    DropCache(player);
    if (!player->cache_wanted || Player_CacheLimit() == 0) return;

    int frames = PassFrameCount(player, player->thread_a_ms, player->thread_b_ms);
    double pass_ms = (double)(player->thread_b_ms - player->thread_a_ms) / player->thread_speed;
    size_t audio = player->decode_audio ? ((size_t)(pass_ms * PLAYER_SAMPLE_RATE / 1000.0) + PLAYER_SAMPLE_RATE / 10) * AUDIO_FRAME_BYTES : 0;
    size_t bytes = (size_t)frames * (player->frame_bytes + sizeof(double)) + audio;
    if (frames <= 0 || !CacheReserve(bytes)) return;
    cache->pixels = malloc((size_t)frames * player->frame_bytes);       // Pages are touched only when stored
    cache->times  = malloc((size_t)frames * sizeof(double));
    cache->audio  = audio > 0 ? malloc(audio) : NULL;
    cache->reserved = bytes;
    if (cache->pixels == NULL || cache->times == NULL || (audio > 0 && cache->audio == NULL)) { DropCache(player); return; }
    cache->active      = true;
    cache->a_ms        = player->thread_a_ms;
    cache->b_ms        = player->thread_b_ms;
    cache->speed       = player->thread_speed;
    cache->frame_count = frames;
    cache->audio_cap   = audio;
    cache->audio_complete = audio == 0;
}

EPlayer_Cache Player_CacheState(Player *player)
{
    pthread_mutex_lock(&player->lock);
    EPlayer_Cache state = EPlayer_Cache_None;
    if (player->cache.active)               state = player->cache.video_complete && player->cache.audio_complete ? EPlayer_Cache_Ready : EPlayer_Cache_Filling;
    else if (player->cache_wanted && Player_CacheLimit() > 0) state = EPlayer_Cache_TooBig;
    pthread_mutex_unlock(&player->lock);
    return state;
}

static void StartThreads(Player *player, int64_t from_ms)
{
    player->thread_start_ms = from_ms;
    player->thread_speed    = player->speed;
    player->thread_loop     = player->loop_enabled && LoopValid(player, player->loop_a_ms, player->loop_b_ms);
    player->thread_a_ms     = player->loop_a_ms;
    player->thread_b_ms     = player->loop_b_ms;
    player->cache_wanted    = player->thread_loop;
    PrepareCache(player);
    player->video_head      = 0;
    player->video_count     = 0;
    player->video_done      = false;
    player->audio_head      = 0;
    player->audio_count     = 0;
    player->audio_done      = !player->decode_audio;
    player->stop_threads    = false;
    pthread_create(&player->video_thread, NULL, VideoThreadMain, player);
    if (player->decode_audio) pthread_create(&player->audio_thread, NULL, AudioThreadMain, player);
    player->threads_running = true;
}
// < THREAD CONTROL

// > LIFETIME
Player *Player_Create(void)
{
    Player *player = calloc(1, sizeof(Player));
    pthread_mutex_init(&player->lock, NULL);
    pthread_cond_init(&player->changed, NULL);
    player->audio      = malloc(AUDIO_RING_BYTES);
    player->speed      = 1.0;
    player->volume     = 1.0f;
    player->mix_gain   = 1.0f;
    player->audio_slot = -1;
    player->loop_a_ms  = -1;
    player->loop_b_ms  = -1;
    return player;
}

static void FreeFrames(Player *player)
{
    for (int i = 0; i < VIDEO_RING; i++) {
        free(player->video[i].pixels);
        player->video[i].pixels = NULL;
    }
    free(player->current);
    player->current     = NULL;
    player->has_current = false;
}

void Player_Clear(Player *player)
{
    StopThreads(player);
    pthread_mutex_lock(&player->lock);
    player->playing = false;
    pthread_mutex_unlock(&player->lock);
    if (player->stream_ready) {
        StopAudioStream(player->stream);
        UnloadAudioStream(player->stream);
        player->stream_ready = false;
    }
    ReleaseAudioSlot(player->audio_slot);
    player->audio_slot      = -1;
    free(player->segments);
    free(player->segment_starts);
    player->segments        = NULL;
    player->segment_starts  = NULL;
    player->segment_count   = 0;
    player->duration_ms     = 0;
    player->position_ms     = 0;
    player->decode_audio    = false;
    player->cache_wanted    = false;
    DropCache(player);
    FreeFrames(player);
}

void Player_Destroy(Player *player)
{
    if (player == NULL) return;
    Player_Clear(player);
    free(player->audio);
    pthread_mutex_destroy(&player->lock);
    pthread_cond_destroy(&player->changed);
    free(player);
}

static void OpenAudioOutput(Player *player)
{
    player->audio_slot = ClaimAudioSlot(player);
    if (player->audio_slot < 0) return;
    SetAudioStreamBufferSizeDefault(2048);
    player->stream       = LoadAudioStream(PLAYER_SAMPLE_RATE, 16, PLAYER_CHANNELS);
    player->stream_ready = IsAudioStreamValid(player->stream);
    if (!player->stream_ready) {
        ReleaseAudioSlot(player->audio_slot);
        player->audio_slot = -1;
        return;
    }
    SetAudioStreamCallback(player->stream, SLOT_CALLBACKS[player->audio_slot]);
    PlayAudioStream(player->stream);
}

void Player_SetSource(Player *player, const Ffmpeg_Segment *segments, int count, Player_Config config)
{
    Player_Clear(player);
    if (config.width < 2)  config.width = 640;
    if (config.height < 2) config.height = 360;
    config.width  &= ~1;
    config.height &= ~1;
    if (config.fps <= 0 || config.fps > 120) config.fps = 30;
    config.audio_output = config.audio_output && !config.audio_manual && IsAudioDeviceReady();
    player->config      = config;
    player->frame_bytes = (size_t)config.width * (size_t)config.height * 4;

    player->segments        = calloc((size_t)(count > 0 ? count : 1), sizeof(Ffmpeg_Segment));
    player->segment_starts  = calloc((size_t)(count > 0 ? count : 1), sizeof(int64_t));
    player->segment_count   = count;
    int64_t at = 0;
    for (int i = 0; i < count; i++) {
        player->segments[i]       = segments[i];
        player->segment_starts[i] = at;
        at += segments[i].end_ms - segments[i].start_ms;
    }
    player->duration_ms = at;

    for (int i = 0; i < VIDEO_RING; i++) player->video[i].pixels = malloc(player->frame_bytes);
    player->current = malloc(player->frame_bytes);
    FillBlack(player->current, player->frame_bytes);

    if (config.audio_output) OpenAudioOutput(player);
    player->config.audio_output = player->stream_ready;
    player->decode_audio        = player->stream_ready || config.audio_manual;
    if (count > 0) Player_Seek(player, 0);
}

const Ffmpeg_Segment *Player_Segments(Player *player, int *count)
{
    if (count != NULL) *count = player->segment_count;
    return player->segments;
}

Player_Config Player_GetConfig(Player *player)
{
    return player->config;
}
// < LIFETIME

// > TRANSPORT
void Player_Seek(Player *player, int64_t time_ms)
{
    if (player->segment_count == 0) return;
    // Seeking to the very end shows the last frame instead of nothing.
    int64_t last_frame = player->duration_ms - (int64_t)ceil(Player_FrameMs(player));
    if (time_ms > last_frame) time_ms = last_frame;
    if (time_ms < 0) time_ms = 0;

    StopThreads(player);
    pthread_mutex_lock(&player->lock);
    player->position_ms         = time_ms;
    player->want_first_frame    = true;
    player->pending_steps       = 0;
    player->needs_resync        = false;
    player->clock_started       = false;
    player->audio_frames_played = 0;
    player->wall_clock_ms       = 0;
    pthread_mutex_unlock(&player->lock);
    StartThreads(player, time_ms);
}

static bool InsideLoop(const Player *player, int64_t time_ms)
{
    return time_ms >= player->loop_a_ms && time_ms < player->loop_b_ms;
}

void Player_Play(Player *player)
{
    if (player->segment_count == 0) return;
    bool looping = player->loop_enabled && LoopValid(player, player->loop_a_ms, player->loop_b_ms);
    bool at_end  = player->position_ms >= player->duration_ms - (int64_t)ceil(Player_FrameMs(player));
    if (at_end && looping)      Player_Seek(player, player->loop_a_ms);
    else if (at_end)            Player_Seek(player, 0);
    else if (player->needs_resync) Player_Seek(player, player->position_ms);
    pthread_mutex_lock(&player->lock);
    player->playing       = true;
    player->pending_steps = 0;          // Playing replaces steps not taken yet
    player->wall_last     = Util_NowSeconds();
    pthread_mutex_unlock(&player->lock);
}

void Player_Pause(Player *player)
{
    pthread_mutex_lock(&player->lock);
    player->playing = false;
    pthread_mutex_unlock(&player->lock);
}

void Player_Toggle(Player *player)
{
    if (player->playing) Player_Pause(player);
    else                 Player_Play(player);
}

void Player_Stop(Player *player)
{
    Player_Pause(player);
    Player_Seek(player, 0);
}

static void PopFrame(Player *player)
{
    VideoSlot *slot = &player->video[player->video_head];
    unsigned char *shown        = player->current;
    player->current             = slot->pixels;
    slot->pixels                = shown;
    player->current_time_ms     = slot->time_ms;
    player->current_stream_ms   = slot->stream_ms;
    player->has_current         = true;
    player->video_head          = (player->video_head + 1) % VIDEO_RING;
    player->video_count--;
}

// Takes the pending forward steps from the decoded frames (lock held). The step starts from the
// shown frame, or from the seek position while a seek's first frame is not shown yet: queued
// frames at or before it are skipped, so each step moves exactly one frame. Returns true when no
// step is left.
static bool ApplySteps(Player *player)
{
    double from_ms = player->want_first_frame ? (double)player->position_ms :
                     player->has_current      ? player->current_time_ms : -1.0;
    while (player->pending_steps > 0) {
        while (player->video_count > 0 && player->video[player->video_head].time_ms <= from_ms + 0.5) {
            player->video_head = (player->video_head + 1) % VIDEO_RING;
            player->video_count--;
        }
        pthread_cond_broadcast(&player->changed);     // Room in the ring for the decoder
        if (player->video_count == 0) return false;
        PopFrame(player);
        from_ms                  = player->current_time_ms;
        player->want_first_frame = false;
        player->position_ms      = (int64_t)(player->current_time_ms + 0.5);
        player->needs_resync     = true;
        player->pending_steps--;
    }
    return true;
}

// Forward steps take the next decoded frame; backward steps seek one frame back.
void Player_StepFrame(Player *player, int direction)
{
    if (player->segment_count == 0) return;
    Player_Pause(player);
    if (direction < 0) {
        int64_t target = (int64_t)floor(player->current_time_ms - Player_FrameMs(player) + 0.5);
        Player_Seek(player, target < 0 ? 0 : target);
        return;
    }
    pthread_mutex_lock(&player->lock);
    player->pending_steps++;
    // Wait briefly for the decoder if it is behind (bounded, never blocks the GUI for long);
    // a step still pending is taken by Player_Update when the frame arrives.
    for (int tries = 0; tries < 20 && !ApplySteps(player) && !player->video_done; tries++) {
        pthread_mutex_unlock(&player->lock);
        Util_SleepMs(5);
        pthread_mutex_lock(&player->lock);
    }
    pthread_mutex_unlock(&player->lock);
}

void Player_SetSpeed(Player *player, double speed)
{
    if (speed < PLAYER_MIN_SPEED) speed = PLAYER_MIN_SPEED;
    if (speed > PLAYER_MAX_SPEED) speed = PLAYER_MAX_SPEED;
    if (fabs(speed - player->speed) < 1e-9) return;
    player->speed = speed;
    if (player->segment_count > 0) Player_Seek(player, player->position_ms);
}

double Player_Speed(Player *player) { return player->speed; }

void Player_SetVolume(Player *player, float volume)
{
    if (volume < 0) volume = 0;
    if (volume > 2) volume = 2;
    pthread_mutex_lock(&player->lock);
    player->volume = volume;
    pthread_mutex_unlock(&player->lock);
}

float Player_Volume(Player *player) { return player->volume; }

void Player_SetMuted(Player *player, bool muted)
{
    pthread_mutex_lock(&player->lock);
    player->muted = muted;
    pthread_mutex_unlock(&player->lock);
}

bool Player_IsMuted(Player *player) { return player->muted; }

void Player_SetMixGain(Player *player, float gain)
{
    pthread_mutex_lock(&player->lock);
    player->mix_gain = gain;
    pthread_mutex_unlock(&player->lock);
}

bool Player_SetLoop(Player *player, int64_t a_ms, int64_t b_ms, bool enabled)
{
    if (enabled && !LoopValid(player, a_ms, b_ms)) {
        Error_Set("A/B range must be at least one frame long, inside 0..%lld ms, with A before B", (long long)player->duration_ms);
        return false;
    }
    bool changed = enabled != player->loop_enabled || (enabled && (a_ms != player->loop_a_ms || b_ms != player->loop_b_ms));
    player->loop_enabled = enabled;
    player->loop_a_ms    = a_ms;
    player->loop_b_ms    = b_ms;
    if (!changed || player->segment_count == 0) return true;
    // Restart the decoders with the new range; when enabling outside it, jump to A.
    int64_t position = player->has_current ? (int64_t)(player->current_time_ms + 0.5) : player->position_ms;
    if (enabled && !InsideLoop(player, position)) position = a_ms;
    Player_Seek(player, position);
    return true;
}

bool Player_LoopEnabled(Player *player) { return player->loop_enabled; }
// < TRANSPORT

// > PRESENTATION
static double ClockMs(Player *player)
{
    if (player->decode_audio) return (double)player->audio_frames_played * 1000.0 / PLAYER_SAMPLE_RATE;
    double now = Util_NowSeconds();
    player->wall_clock_ms += (now - player->wall_last) * 1000.0;
    player->wall_last      = now;
    return player->wall_clock_ms;
}

bool Player_Update(Player *player)
{
    if (player->segment_count == 0) return false;
    bool new_frame = false;
    pthread_mutex_lock(&player->lock);

    if (player->playing && !player->clock_started) {
        bool video_ready = player->video_count > 0 || player->video_done;
        bool audio_ready = !player->decode_audio || player->audio_done || player->audio_count >= AUDIO_START_BYTES;
        if (video_ready && audio_ready) {
            player->clock_started = true;
            player->wall_last     = Util_NowSeconds();
        }
    }

    if (player->playing && player->clock_started) {
        double clock_ms = ClockMs(player);
        while (player->video_count > 0 && player->video[player->video_head].stream_ms <= clock_ms) {
            PopFrame(player);
            new_frame = true;
        }
        player->want_first_frame = false;
        double frame_ms = Player_FrameMs(player);
        if (player->has_current) {
            double ahead = (clock_ms - player->current_stream_ms) * player->thread_speed;
            if (ahead < 0) ahead = 0;
            if (ahead > frame_ms) ahead = frame_ms;
            player->position_ms = (int64_t)(player->current_time_ms + ahead);
        }
        bool finished = !player->thread_loop && player->video_done && player->video_count == 0 &&
                        clock_ms >= player->current_stream_ms + frame_ms / player->thread_speed;
        if (finished) {
            player->playing     = false;
            player->position_ms = player->duration_ms;
        }
        pthread_cond_broadcast(&player->changed);
    } else if (player->pending_steps > 0) {
        int before = player->pending_steps;
        ApplySteps(player);
        new_frame = player->pending_steps < before;
    } else if (player->want_first_frame && player->video_count > 0) {
        PopFrame(player);
        player->want_first_frame = false;
        new_frame = true;
        pthread_cond_broadcast(&player->changed);
    }
    pthread_mutex_unlock(&player->lock);
    return new_frame;
}

const unsigned char *Player_Frame(Player *player, int *width, int *height, int64_t *time_ms)
{
    if (width != NULL)   *width   = player->config.width;
    if (height != NULL)  *height  = player->config.height;
    if (time_ms != NULL) *time_ms = (int64_t)(player->current_time_ms + 0.5);
    return player->has_current ? player->current : NULL;
}

int64_t Player_Position(Player *player)       { return player->position_ms; }

double Player_ClockMs(Player *player)
{
    pthread_mutex_lock(&player->lock);
    double clock_ms = player->decode_audio ? (double)player->audio_frames_played * 1000.0 / PLAYER_SAMPLE_RATE : player->wall_clock_ms;
    pthread_mutex_unlock(&player->lock);
    return clock_ms;
}

int64_t Player_Duration(Player *player)       { return player->duration_ms; }
bool    Player_IsPlaying(Player *player)      { return player->playing; }
bool    Player_HasSource(Player *player)      { return player->segment_count > 0; }
bool    Player_HasAudioOutput(Player *player) { return player->stream_ready; }
double  Player_FrameMs(Player *player)        { return 1000.0 / (player->config.fps > 0 ? player->config.fps : 30.0); }
// < PRESENTATION
