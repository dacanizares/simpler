#pragma once
// Playback of a list of segments (one media, one block, or a whole timeline).
//
// Architecture (see docs/playback.md):
//   video thread : ffmpeg -> raw RGBA frames at a fixed preview fps -> bounded frame ring
//   audio thread : ffmpeg -> s16le stereo 48 kHz                     -> bounded byte ring
//   audio device : raylib audio callback pulls from the byte ring and advances the clock
//   main thread  : Player_Update() shows the newest frame whose time <= clock
// Nothing here blocks the GUI thread; seeking restarts the decoders at the new time.

#include <stdbool.h>
#include <stdint.h>
#include "ffmpeg.h"

#define PLAYER_SAMPLE_RATE  48000
#define PLAYER_CHANNELS     2

typedef struct Player Player;

typedef struct {
    int     width;          // Output frame size (even numbers)
    int     height;
    double  fps;            // Preview frame rate
    bool    audio_output;   // Send audio to the raylib audio device (needs InitAudioDevice)
} Player_Config;

Player     *Player_Create(void);
void        Player_Destroy(Player *player);

void        Player_SetSource(Player *player, const Ffmpeg_Segment *segments, int count, Player_Config config);
void        Player_Clear(Player *player);

void        Player_Play(Player *player);
void        Player_Pause(Player *player);
void        Player_Toggle(Player *player);
void        Player_Stop(Player *player);
void        Player_Seek(Player *player, int64_t time_ms);
void        Player_StepFrame(Player *player, int direction);

// Call once per GUI frame. Returns true when a new frame is ready in Player_Frame().
bool        Player_Update(Player *player);
const unsigned char *Player_Frame(Player *player, int *width, int *height, int64_t *time_ms);

int64_t     Player_Position(Player *player);
int64_t     Player_Duration(Player *player);
bool        Player_IsPlaying(Player *player);
bool        Player_HasSource(Player *player);
double      Player_FrameMs(Player *player);
