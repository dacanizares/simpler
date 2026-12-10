#pragma once
// Playback of a list of segments (one media, one block, or a whole timeline).
//
// Every Player is an independent instance: its own decoder threads, buffers, clock, audio
// stream, volume, speed and A/B loop. Nothing is shared between players except the immutable
// segment paths they were given. Any number of players can play at the same time.
//
// Architecture (see docs/playback.md):
//   video thread : ffmpeg -> raw RGBA frames at a fixed preview fps -> bounded frame ring
//   audio thread : ffmpeg -> s16le stereo 48 kHz (atempo for speed) -> bounded byte ring
//   audio device : raylib audio stream callback pulls from the byte ring and advances the clock
//   main thread  : Player_Update() shows the newest frame whose stream time <= clock
// Nothing here blocks the GUI thread; seeking restarts the decoders at the new time.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ffmpeg.h"

#define PLAYER_SAMPLE_RATE  48000
#define PLAYER_CHANNELS     2
#define PLAYER_MAX_AUDIO    16          // Players that can output audio at the same time
#define PLAYER_MIN_SPEED    0.25
#define PLAYER_MAX_SPEED    4.0

typedef struct Player Player;

typedef struct {
    int     width;          // Output frame size (even numbers)
    int     height;
    double  fps;            // Preview frame rate
    bool    audio_output;   // Decode audio and send it to the raylib audio device (needs InitAudioDevice)
    bool    audio_manual;   // Decode audio but do not open a device: the caller pulls it with Player_MixAudio (tests)
} Player_Config;

Player     *Player_Create(void);
void        Player_Destroy(Player *player);

void        Player_SetSource(Player *player, const Ffmpeg_Segment *segments, int count, Player_Config config);
void        Player_Clear(Player *player);
const Ffmpeg_Segment *Player_Segments(Player *player, int *count);
Player_Config Player_GetConfig(Player *player);

void        Player_Play(Player *player);
void        Player_Pause(Player *player);
void        Player_Toggle(Player *player);
void        Player_Stop(Player *player);
void        Player_Seek(Player *player, int64_t time_ms);
void        Player_StepFrame(Player *player, int direction);

// Speed (0.25..4) restarts the decoders at the current position. Pitch is preserved.
void        Player_SetSpeed(Player *player, double speed);
double      Player_Speed(Player *player);
// Volume 0..2 (1 = unchanged), mute, and a mix gain the caller uses for headroom when several
// players are audible. All are per player and applied in software to this player's samples only.
void        Player_SetVolume(Player *player, float volume);
float       Player_Volume(Player *player);
void        Player_SetMuted(Player *player, bool muted);
bool        Player_IsMuted(Player *player);
void        Player_SetMixGain(Player *player, float gain);

// A/B repeat over [a_ms, b_ms): A inclusive, B exclusive. Returns false (and changes nothing)
// for an invalid range. Disabling keeps the range stored.
bool        Player_SetLoop(Player *player, int64_t a_ms, int64_t b_ms, bool enabled);
bool        Player_LoopEnabled(Player *player);

// Loop cache: with A/B repeat, the first whole pass over A..B keeps its frames and audio in
// memory, and later passes (or a seek inside A..B) are served from there without ffmpeg or the
// disk. All players share one limit in bytes (0 = off); a range that does not fit is decoded on
// every pass as before. The cache is dropped when A/B, the speed or the source change.
typedef enum {
    EPlayer_Cache_None,         // No repeat, or the cache is off
    EPlayer_Cache_TooBig,       // Repeat on, but the range does not fit in the limit left
    EPlayer_Cache_Filling,      // Storing the first pass
    EPlayer_Cache_Ready         // Every pass comes from memory
} EPlayer_Cache;

void        Player_SetCacheLimit(size_t bytes);
size_t      Player_CacheLimit(void);
size_t      Player_CacheUsed(void);             // Reserved by every player
EPlayer_Cache Player_CacheState(Player *player);

// Call once per GUI frame. Returns true when a new frame is ready in Player_Frame().
bool        Player_Update(Player *player);
const unsigned char *Player_Frame(Player *player, int *width, int *height, int64_t *time_ms);

// Fills `frames` stereo s16 frames of output and advances the clock (the audio callback uses it;
// tests call it directly with audio_manual).
void        Player_MixAudio(Player *player, short *out, unsigned int frames);

int64_t     Player_Position(Player *player);
double      Player_ClockMs(Player *player);      // Output clock (stream time since the last seek)
int64_t     Player_Duration(Player *player);
bool        Player_IsPlaying(Player *player);
bool        Player_HasSource(Player *player);
bool        Player_HasAudioOutput(Player *player);
double      Player_FrameMs(Player *player);
