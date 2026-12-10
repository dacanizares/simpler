#pragma once
// FFmpeg / FFprobe as subprocesses.
//
// Every command is an argv array passed to execvp(): no shell is involved, so
// file names with spaces, quotes or '$' are safe. Input/output paths are given
// with the "file:" protocol prefix so names containing ':' are not mistaken
// for URLs.
//
// Override the executables with the FFMPEG and FFPROBE environment variables.

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include "util.h"

// > PROCESSES
typedef struct {
    pid_t   pid;
    int     out_fd;     // Child stdout when captured, otherwise -1
} Ffmpeg_Process;

bool    Ffmpeg_Spawn(Ffmpeg_Process *process, const char *const argv[], bool capture_stdout, const char *stderr_path);
bool    Ffmpeg_ReadExact(Ffmpeg_Process *process, void *buffer, size_t size);
char   *Ffmpeg_ReadAll(Ffmpeg_Process *process);
int     Ffmpeg_Wait(Ffmpeg_Process *process);
void    Ffmpeg_Kill(Ffmpeg_Process *process);
const char *Ffmpeg_Binary(void);
const char *Ffprobe_Binary(void);
void    Ffmpeg_InputArg(char *out, size_t size, const char *path);

// > INSPECTION
typedef struct {
    bool    has_video;
    int     width;
    int     height;
    char    fps[32];            // Rational as reported, e.g. "30000/1001"
    char    video_codec[32];
    int64_t duration_ms;
    bool    has_audio;
    char    audio_codec[32];
    int     sample_rate;
    int     channels;
} Ffmpeg_ProbeInfo;

bool    Ffmpeg_Probe(const char *path, Ffmpeg_ProbeInfo *info);
bool    Ffmpeg_ExtractFrame(const char *path, int64_t time_ms, int max_width, const char *out_png);
double  Ffmpeg_ParseRational(const char *text);

// > EXPORT
typedef struct {
    int     width;
    int     height;
    char    fps[32];
    char    video_codec[32];
    int     crf;
    char    preset[32];
    char    audio_codec[32];
    int     audio_bitrate_k;
    int     sample_rate;
    int     max_inputs;         // Entries per ffmpeg run; longer timelines are exported in parts
    int     memory_limit_mb;    // Stop ffmpeg above this resident memory; 0 = half of the RAM
} Ffmpeg_ExportSettings;

#define FFMPEG_DEFAULT_MAX_INPUTS   16
#define FFMPEG_MAX_INPUTS_LIMIT     200     // Keeps -filter_complex under the 128 KiB argument limit

// One contiguous piece of source media, already resolved to an absolute path.
typedef struct {
    char    path[PATH_LEN];
    int64_t start_ms;
    int64_t end_ms;
    bool    has_video;
    bool    has_audio;
    int     channels;           // Of the source sound; 1 = mono, played on both sides at full level
    // Sound envelope (timeline clips): applied only when `envelope` is set.
    bool    envelope;
    int64_t fade_in_ms;
    int64_t fade_out_ms;
    float   gain;
} Ffmpeg_Segment;

// "pan=stereo|c0=c0|c1=c0," for a mono segment (ffmpeg's own upmix puts mono at -3 dB on each
// side; editors such as Audacity play it at full level on both), else "".
const char *Ffmpeg_MonoUpmix(const Ffmpeg_Segment *segment);
// Filter that applies a segment's envelope to its sound, for a stream that starts `offset_ms`
// into the segment (timestamps from 0); the output is stereo. Empty when the segment has no envelope.
// Sound-only outputs, by extension (.mp3 .m4a .opus .ogg .flac .wav): no picture, one ffmpeg run.
bool    Ffmpeg_IsAudioOutput(const char *path);
void    Ffmpeg_EnvelopeFilter(const Ffmpeg_Segment *segment, int64_t offset_ms, char *out, size_t size);

// One track of a layered export: segments covering the whole length (gaps have an empty path).
typedef struct {
    Ffmpeg_Segment  *segments;
    int             count;
    float           volume;
    bool            muted;
} Ffmpeg_Layer;

typedef enum {
    EFfmpeg_Export_Idle,
    EFfmpeg_Export_Running,
    EFfmpeg_Export_Done,
    EFfmpeg_Export_Failed,
    EFfmpeg_Export_Cancelled
} EFfmpeg_ExportState;

typedef struct {
    // Inputs (owned by the job)
    Ffmpeg_Segment          *segments;
    int                     segment_count;
    Ffmpeg_Layer            *layers;        // Layered export (several tracks), bottom to top; one ffmpeg run
    int                     layer_count;
    Ffmpeg_ExportSettings   settings;
    char                    output_path[PATH_LEN];
    char                    log_path[PATH_LEN];
    // Progress, written by the export thread and read by anyone
    volatile int64_t        done_ms;
    int64_t                 total_ms;
    volatile int            state;      // EFfmpeg_ExportState
    volatile bool           cancel;
    volatile int            step;           // 1-based ffmpeg run, of step_count
    volatile int            step_count;
    int64_t                 memory_limit_mb;    // Effective limit of this run
    volatile int64_t        peak_memory_mb;     // Largest ffmpeg resident memory seen
    char                    error[1024];
} Ffmpeg_Export;

Ffmpeg_ExportSettings   Ffmpeg_DefaultExportSettings(void);
bool    Ffmpeg_ValidateExportSettings(const Ffmpeg_ExportSettings *settings);
// An export is one ffmpeg run, or one run per `max_inputs` entries plus a final join.
int     Ffmpeg_ExportStepCount(const Ffmpeg_Export *job);
int     Ffmpeg_BuildExportStepArgs(const Ffmpeg_Export *job, int step, char ***out_argv);
int64_t Ffmpeg_ProcessMemoryMb(pid_t pid);
int64_t Ffmpeg_MemoryLimitMb(const Ffmpeg_ExportSettings *settings);
void    Ffmpeg_FreeArgs(char **argv, int argc);
// True when any piece of the job has a picture (otherwise a sound file is the natural output).
bool    Ffmpeg_ExportHasPicture(const Ffmpeg_Export *job);
bool    Ffmpeg_RunExport(Ffmpeg_Export *job, void (*on_progress)(const Ffmpeg_Export *job, void *user), void *user);
bool    Ffmpeg_StartExportThread(Ffmpeg_Export *job);
void    Ffmpeg_JoinExportThread(Ffmpeg_Export *job);
void    Ffmpeg_FreeExport(Ffmpeg_Export *job);
