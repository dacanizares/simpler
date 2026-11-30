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
    double          time_ms;
} VideoSlot;

struct Player {
    // Source
    Ffmpeg_Segment  *segments;
    int64_t         *segment_starts;    // Timeline start of each segment
    int             segment_count;
    int64_t         duration_ms;
    Player_Config   config;
    size_t          frame_bytes;

    // Shared state (guarded by lock)
    pthread_mutex_t lock;
    pthread_cond_t  changed;
    bool            stop_threads;
    bool            threads_running;
    pthread_t       video_thread;
    pthread_t       audio_thread;
    pid_t           video_pid;
    pid_t           audio_pid;
    int64_t         thread_start_ms;

    VideoSlot       video[VIDEO_RING];
    int             video_head;
    int             video_count;
    bool            video_done;

    unsigned char   *audio;
    size_t          audio_head;
    size_t          audio_count;
    bool            audio_done;

    // Playback clock
    bool            playing;
    bool            clock_started;      // Waits for buffers before the clock runs
    int64_t         origin_ms;          // Position when the clock started
    double          wall_start;
    int64_t         audio_frames_played;
    bool            needs_resync;       // Frame stepping moved video away from audio
    bool            want_first_frame;
    int64_t         position_ms;

    // Presented frame (main thread only)
    unsigned char   *current;
    double          current_time_ms;
    bool            has_current;

    AudioStream     stream;
    bool            stream_ready;
};

// The raylib audio callback has no user pointer: one active player at a time.
static Player *ACTIVE_PLAYER = NULL;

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
// < HELPERS

// > VIDEO THREAD
static bool SpawnVideoDecoder(Player *player, const Ffmpeg_Segment *segment, int64_t offset_ms, Ffmpeg_Process *process)
{
    char input[PATH_LEN + 8], seek[32], duration[32], filter[256], fps[32];
    Ffmpeg_InputArg(input, sizeof(input), segment->path);
    SecondsArg(seek, sizeof(seek), (double)(segment->start_ms + offset_ms));
    SecondsArg(duration, sizeof(duration), (double)(segment->end_ms - segment->start_ms - offset_ms));
    snprintf(fps, sizeof(fps), "%.6f", player->config.fps);
    snprintf(filter, sizeof(filter),
        "fps=%s,scale=%d:%d:force_original_aspect_ratio=decrease,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black,format=rgba",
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

static void *VideoThreadMain(void *data)
{
    Player *player      = data;
    double frame_ms     = 1000.0 / player->config.fps;
    int64_t from_ms     = player->thread_start_ms;

    for (int index = SegmentAt(player, from_ms); index < player->segment_count && !ShouldStop(player); index++) {
        const Ffmpeg_Segment *segment = &player->segments[index];
        int64_t segment_start   = player->segment_starts[index];
        int64_t offset_ms       = from_ms > segment_start ? from_ms - segment_start : 0;
        double remaining_ms     = (double)(segment->end_ms - segment->start_ms - offset_ms);
        int frame_count         = (int)ceil(remaining_ms / frame_ms - 1e-6);

        Ffmpeg_Process process  = { -1, -1 };
        bool decoding = segment->has_video && SpawnVideoDecoder(player, segment, offset_ms, &process);
        if (decoding && !TrackProcess(player, &player->video_pid, &process)) break;

        for (int n = 0; n < frame_count; n++) {
            VideoSlot *slot = WaitForVideoSlot(player);
            if (slot == NULL) break;
            if (decoding && !Ffmpeg_ReadExact(&process, slot->pixels, player->frame_bytes)) decoding = false;
            if (!decoding) FillBlack(slot->pixels, player->frame_bytes);
            slot->time_ms = (double)(segment_start + offset_ms) + n * frame_ms;
            CommitVideoSlot(player);
        }
        if (process.pid > 0) ForgetProcess(player, &player->video_pid, &process);
    }

    pthread_mutex_lock(&player->lock);
    player->video_done = true;
    pthread_cond_broadcast(&player->changed);
    pthread_mutex_unlock(&player->lock);
    return NULL;
}
// < VIDEO THREAD

// > AUDIO THREAD
static bool SpawnAudioDecoder(const Ffmpeg_Segment *segment, int64_t offset_ms, Ffmpeg_Process *process)
{
    char input[PATH_LEN + 8], seek[32], duration[32], rate[16], channels[8];
    Ffmpeg_InputArg(input, sizeof(input), segment->path);
    SecondsArg(seek, sizeof(seek), (double)(segment->start_ms + offset_ms));
    SecondsArg(duration, sizeof(duration), (double)(segment->end_ms - segment->start_ms - offset_ms));
    snprintf(rate, sizeof(rate), "%d", PLAYER_SAMPLE_RATE);
    snprintf(channels, sizeof(channels), "%d", PLAYER_CHANNELS);
    const char *argv[] = {
        Ffmpeg_Binary(), "-nostdin", "-v", "error", "-ss", seek, "-t", duration, "-i", input,
        "-vn", "-sn", "-ac", channels, "-ar", rate, "-f", "s16le", "pipe:1", NULL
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

static void *AudioThreadMain(void *data)
{
    Player *player  = data;
    int64_t from_ms = player->thread_start_ms;
    unsigned char chunk[AUDIO_CHUNK_FRAMES * AUDIO_FRAME_BYTES];

    for (int index = SegmentAt(player, from_ms); index < player->segment_count && !ShouldStop(player); index++) {
        const Ffmpeg_Segment *segment = &player->segments[index];
        int64_t segment_start   = player->segment_starts[index];
        int64_t offset_ms       = from_ms > segment_start ? from_ms - segment_start : 0;
        int64_t remaining_ms    = segment->end_ms - segment->start_ms - offset_ms;
        // Every segment produces exactly its length in samples, so audio never drifts from video.
        int64_t total_bytes     = remaining_ms * PLAYER_SAMPLE_RATE / 1000 * AUDIO_FRAME_BYTES;

        Ffmpeg_Process process  = { -1, -1 };
        bool decoding = segment->has_audio && SpawnAudioDecoder(segment, offset_ms, &process);
        if (decoding && !TrackProcess(player, &player->audio_pid, &process)) break;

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
            stopped = !PushAudio(player, chunk, got);
            total_bytes -= (int64_t)got;
        }
        if (process.pid > 0) ForgetProcess(player, &player->audio_pid, &process);
        if (stopped) break;
    }

    pthread_mutex_lock(&player->lock);
    player->audio_done = true;
    pthread_cond_broadcast(&player->changed);
    pthread_mutex_unlock(&player->lock);
    return NULL;
}

static void PlayerAudioCallback(void *buffer, unsigned int frames)
{
    Player *player  = ACTIVE_PLAYER;
    size_t bytes    = (size_t)frames * AUDIO_FRAME_BYTES;
    unsigned char *out = buffer;
    memset(out, 0, bytes);
    if (player == NULL) return;

    pthread_mutex_lock(&player->lock);
    if (player->playing && player->clock_started) {
        size_t take = player->audio_count < bytes ? player->audio_count : bytes;
        for (size_t i = 0; i < take; i++) out[i] = player->audio[(player->audio_head + i) % AUDIO_RING_BYTES];
        player->audio_head  = (player->audio_head + take) % AUDIO_RING_BYTES;
        player->audio_count -= take;
        // After the last segment, keep the clock running on silence.
        size_t counted = player->audio_done ? bytes : take;
        player->audio_frames_played += (int64_t)(counted / AUDIO_FRAME_BYTES);
        pthread_cond_broadcast(&player->changed);
    }
    pthread_mutex_unlock(&player->lock);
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
    if (player->config.audio_output) pthread_join(player->audio_thread, NULL);
    player->threads_running = false;
    player->stop_threads    = false;
}

static void StartThreads(Player *player, int64_t from_ms)
{
    player->thread_start_ms = from_ms;
    player->video_head      = 0;
    player->video_count     = 0;
    player->video_done      = false;
    player->audio_head      = 0;
    player->audio_count     = 0;
    player->audio_done      = !player->config.audio_output;
    player->stop_threads    = false;
    pthread_create(&player->video_thread, NULL, VideoThreadMain, player);
    if (player->config.audio_output) pthread_create(&player->audio_thread, NULL, AudioThreadMain, player);
    player->threads_running = true;
}
// < THREAD CONTROL

// > LIFETIME
Player *Player_Create(void)
{
    Player *player = calloc(1, sizeof(Player));
    pthread_mutex_init(&player->lock, NULL);
    pthread_cond_init(&player->changed, NULL);
    player->audio = malloc(AUDIO_RING_BYTES);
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
    if (ACTIVE_PLAYER == player) ACTIVE_PLAYER = NULL;
    free(player->segments);
    free(player->segment_starts);
    player->segments        = NULL;
    player->segment_starts  = NULL;
    player->segment_count   = 0;
    player->duration_ms     = 0;
    player->position_ms     = 0;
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

void Player_SetSource(Player *player, const Ffmpeg_Segment *segments, int count, Player_Config config)
{
    Player_Clear(player);
    if (config.width < 2)  config.width = 640;
    if (config.height < 2) config.height = 360;
    config.width  &= ~1;
    config.height &= ~1;
    if (config.fps <= 0 || config.fps > 120) config.fps = 30;
    config.audio_output = config.audio_output && IsAudioDeviceReady();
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

    if (config.audio_output) {
        SetAudioStreamBufferSizeDefault(2048);
        player->stream = LoadAudioStream(PLAYER_SAMPLE_RATE, 16, PLAYER_CHANNELS);
        player->stream_ready = IsAudioStreamValid(player->stream);
        if (player->stream_ready) {
            ACTIVE_PLAYER = player;
            SetAudioStreamCallback(player->stream, PlayerAudioCallback);
            PlayAudioStream(player->stream);
        } else {
            player->config.audio_output = false;
        }
    }
    if (count > 0) Player_Seek(player, 0);
}
// < LIFETIME

// > TRANSPORT
void Player_Seek(Player *player, int64_t time_ms)
{
    if (player->segment_count == 0) return;
    // Seeking to the very end shows the last frame instead of nothing.
    int64_t last_frame = player->duration_ms - (int64_t)ceil(1000.0 / player->config.fps);
    if (time_ms > last_frame) time_ms = last_frame;
    if (time_ms < 0) time_ms = 0;

    bool was_playing = player->playing;
    StopThreads(player);
    pthread_mutex_lock(&player->lock);
    player->position_ms         = time_ms;
    player->want_first_frame    = true;
    player->needs_resync        = false;
    player->clock_started       = false;
    player->playing             = was_playing;
    pthread_mutex_unlock(&player->lock);
    StartThreads(player, time_ms);
}

void Player_Play(Player *player)
{
    if (player->segment_count == 0) return;
    bool at_end = player->position_ms >= player->duration_ms - (int64_t)ceil(1000.0 / player->config.fps);
    if (at_end) Player_Seek(player, 0);
    else if (player->needs_resync) Player_Seek(player, player->position_ms);
    pthread_mutex_lock(&player->lock);
    player->playing       = true;
    player->clock_started = false;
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
    // Wait briefly for the decoder if it is behind (bounded, never blocks the GUI for long).
    for (int tries = 0; player->video_count == 0 && !player->video_done && tries < 20; tries++) {
        pthread_mutex_unlock(&player->lock);
        Util_SleepMs(5);
        pthread_mutex_lock(&player->lock);
    }
    player->want_first_frame = false;
    if (player->video_count > 0) {
        VideoSlot *slot = &player->video[player->video_head];
        unsigned char *shown = player->current;
        player->current         = slot->pixels;
        slot->pixels            = shown;
        player->current_time_ms = slot->time_ms;
        player->has_current     = true;
        player->video_head      = (player->video_head + 1) % VIDEO_RING;
        player->video_count--;
        player->position_ms     = (int64_t)(slot->time_ms + 0.5);
        player->needs_resync    = true;
        pthread_cond_broadcast(&player->changed);
    }
    pthread_mutex_unlock(&player->lock);
}
// < TRANSPORT

// > PRESENTATION
static void PopFrame(Player *player)
{
    VideoSlot *slot = &player->video[player->video_head];
    unsigned char *shown    = player->current;
    player->current         = slot->pixels;
    slot->pixels            = shown;
    player->current_time_ms = slot->time_ms;
    player->has_current     = true;
    player->video_head      = (player->video_head + 1) % VIDEO_RING;
    player->video_count--;
}

bool Player_Update(Player *player)
{
    if (player->segment_count == 0) return false;
    bool new_frame = false;
    pthread_mutex_lock(&player->lock);

    if (player->playing && !player->clock_started) {
        bool video_ready = player->video_count > 0 || player->video_done;
        bool audio_ready = !player->config.audio_output || player->audio_done || player->audio_count >= AUDIO_START_BYTES;
        if (video_ready && audio_ready) {
            player->clock_started       = true;
            player->origin_ms           = player->position_ms;
            player->audio_frames_played = 0;
            player->wall_start          = Util_NowSeconds();
        }
    }

    if (player->playing && player->clock_started) {
        double clock_ms;
        if (player->config.audio_output) {
            clock_ms = (double)player->origin_ms + (double)player->audio_frames_played * 1000.0 / PLAYER_SAMPLE_RATE;
        } else {
            clock_ms = (double)player->origin_ms + (Util_NowSeconds() - player->wall_start) * 1000.0;
        }
        while (player->video_count > 0 && player->video[player->video_head].time_ms <= clock_ms) {
            PopFrame(player);
            new_frame = true;
        }
        player->want_first_frame = false;
        player->position_ms = (int64_t)clock_ms;
        bool finished = clock_ms >= (double)player->duration_ms || (player->video_done && player->video_count == 0 &&
                        clock_ms >= player->current_time_ms + 1000.0 / player->config.fps);
        if (finished) {
            player->playing     = false;
            player->position_ms = player->duration_ms;
        }
        pthread_cond_broadcast(&player->changed);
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

int64_t Player_Position(Player *player)  { return player->position_ms; }
int64_t Player_Duration(Player *player)  { return player->duration_ms; }
bool    Player_IsPlaying(Player *player) { return player->playing; }
bool    Player_HasSource(Player *player) { return player->segment_count > 0; }
double  Player_FrameMs(Player *player)   { return 1000.0 / (player->config.fps > 0 ? player->config.fps : 30.0); }
// < PRESENTATION
