#include "ffmpeg.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <unistd.h>

// > PROCESSES
const char *Ffmpeg_Binary(void)
{
    const char *custom = getenv("FFMPEG");
    return custom != NULL && custom[0] != '\0' ? custom : "ffmpeg";
}

const char *Ffprobe_Binary(void)
{
    const char *custom = getenv("FFPROBE");
    return custom != NULL && custom[0] != '\0' ? custom : "ffprobe";
}

// "file:" keeps ffmpeg from treating "a:b.mp4" or "-x.mp4" as a protocol or option.
void Ffmpeg_InputArg(char *out, size_t size, const char *path)
{
    snprintf(out, size, "file:%s", path);
}

bool Ffmpeg_Spawn(Ffmpeg_Process *process, const char *const argv[], bool capture_stdout, const char *stderr_path)
{
    process->pid    = -1;
    process->out_fd = -1;

    int out_pipe[2] = { -1, -1 };
    if (capture_stdout && pipe2(out_pipe, O_CLOEXEC) != 0) {
        Error_Set("pipe failed: %s", strerror(errno));
        return false;
    }

    // Open redirections before fork: the child should only dup2 and exec.
    int null_fd = open("/dev/null", O_RDWR | O_CLOEXEC);
    int err_fd  = stderr_path != NULL ? open(stderr_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : -1;
    if (err_fd < 0) err_fd = null_fd;

    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) {
        Error_Set("fork failed: %s", strerror(errno));
        if (capture_stdout) { close(out_pipe[0]); close(out_pipe[1]); }
        if (err_fd != null_fd) close(err_fd);
        close(null_fd);
        return false;
    }

    if (pid == 0) {
#ifdef __linux__
        // Never outlive the editor: if it crashes or is killed, its decoders and exports stop
        // too instead of running on as orphans (an orphaned export kept growing in memory).
        // Linux sends this when the *thread* that forked exits; every caller waits for or kills
        // its child from the thread that spawned it.
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent) _exit(127);
#endif
        dup2(null_fd, STDIN_FILENO);
        dup2(capture_stdout ? out_pipe[1] : null_fd, STDOUT_FILENO);
        dup2(err_fd, STDERR_FILENO);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }

    if (capture_stdout) {
        close(out_pipe[1]);
        process->out_fd = out_pipe[0];
    }
    if (err_fd != null_fd) close(err_fd);
    close(null_fd);
    process->pid = pid;
    return true;
}

bool Ffmpeg_ReadExact(Ffmpeg_Process *process, void *buffer, size_t size)
{
    size_t used = 0;
    while (used < size) {
        ssize_t got = read(process->out_fd, (char *)buffer + used, size - used);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        used += (size_t)got;
    }
    return true;
}

char *Ffmpeg_ReadAll(Ffmpeg_Process *process)
{
    size_t cap = 4096, used = 0;
    char *data = malloc(cap);
    for (;;) {
        if (used + 1 >= cap) { cap *= 2; data = realloc(data, cap); }
        ssize_t got = read(process->out_fd, data + used, cap - used - 1);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        used += (size_t)got;
    }
    data[used] = '\0';
    return data;
}

// Returns the exit code, or -1 if the process died from a signal.
int Ffmpeg_Wait(Ffmpeg_Process *process)
{
    if (process->out_fd >= 0) {
        close(process->out_fd);
        process->out_fd = -1;
    }
    if (process->pid <= 0) return -1;
    int status = 0;
    while (waitpid(process->pid, &status, 0) < 0 && errno == EINTR) {}
    process->pid = -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void Ffmpeg_Kill(Ffmpeg_Process *process)
{
    if (process->pid > 0) kill(process->pid, SIGKILL);
    Ffmpeg_Wait(process);
}
// < PROCESSES

// > INSPECTION
double Ffmpeg_ParseRational(const char *text)
{
    if (text == NULL || text[0] == '\0') return 0.0;
    char *end = NULL;
    double num = strtod(text, &end);
    if (end != NULL && *end == '/') {
        double den = strtod(end + 1, NULL);
        return den != 0.0 ? num / den : 0.0;
    }
    return num;
}

static void StripQuotes(char *value)
{
    size_t length = strlen(value);
    if (length >= 2 && value[0] == '"' && value[length - 1] == '"') {
        memmove(value, value + 1, length - 2);
        value[length - 2] = '\0';
    }
}

bool Ffmpeg_Probe(const char *path, Ffmpeg_ProbeInfo *info)
{
    *info = (Ffmpeg_ProbeInfo){ 0 };
    if (!Util_FileExists(path)) {
        Error_Set("media file not found: %s", path);
        return false;
    }

    char input[PATH_LEN + 8];
    Ffmpeg_InputArg(input, sizeof(input), path);
    const char *argv[] = {
        Ffprobe_Binary(), "-v", "error",
        "-show_entries",
        "format=duration:stream=index,codec_type,codec_name,width,height,avg_frame_rate,r_frame_rate,sample_rate,channels,duration:stream_disposition=attached_pic",
        "-of", "flat", input, NULL
    };
    Ffmpeg_Process process;
    if (!Ffmpeg_Spawn(&process, argv, true, NULL)) return false;
    char *output = Ffmpeg_ReadAll(&process);
    int exit_code = Ffmpeg_Wait(&process);
    if (exit_code != 0) {
        free(output);
        Error_Set(exit_code == 127 ? "ffprobe not found (set FFPROBE)" : "ffprobe could not read '%s'", path);
        return false;
    }

    // Stream fields arrive as: streams.stream.<n>.<field>="value"
    int video_stream = -1, audio_stream = -1;
    double format_duration = 0, video_duration = 0, audio_duration = 0;
    char rframe_rate[32] = "";

    for (int pass = 0; pass < 2; pass++) {
        char *copy = Util_StringDup(output);
        for (char *line = strtok(copy, "\n"); line != NULL; line = strtok(NULL, "\n")) {
            char *equals = strchr(line, '=');
            if (equals == NULL) continue;
            *equals = '\0';
            char *key = line;
            char value[256];
            Util_CopyString(value, sizeof(value), equals + 1);
            StripQuotes(value);

            if (strcmp(key, "format.duration") == 0) { format_duration = strtod(value, NULL); continue; }

            int stream = -1;
            char field[128] = "";
            if (sscanf(key, "streams.stream.%d.%127s", &stream, field) != 2) continue;

            // Pass 0 picks the first real video and audio streams.
            if (pass == 0) {
                if (strcmp(field, "codec_type") != 0) continue;
                if (strcmp(value, "video") == 0 && video_stream < 0) video_stream = stream;
                if (strcmp(value, "audio") == 0 && audio_stream < 0) audio_stream = stream;
                continue;
            }
            if (stream == video_stream) {
                if (strcmp(field, "disposition.attached_pic") == 0 && strcmp(value, "1") == 0) info->has_video = false;
                if (strcmp(field, "codec_name") == 0)       Util_CopyString(info->video_codec, sizeof(info->video_codec), value);
                if (strcmp(field, "width") == 0)            info->width  = atoi(value);
                if (strcmp(field, "height") == 0)           info->height = atoi(value);
                if (strcmp(field, "avg_frame_rate") == 0)   Util_CopyString(info->fps, sizeof(info->fps), value);
                if (strcmp(field, "r_frame_rate") == 0)     Util_CopyString(rframe_rate, sizeof(rframe_rate), value);
                if (strcmp(field, "duration") == 0)         video_duration = strtod(value, NULL);
            }
            if (stream == audio_stream) {
                if (strcmp(field, "codec_name") == 0)   Util_CopyString(info->audio_codec, sizeof(info->audio_codec), value);
                if (strcmp(field, "sample_rate") == 0)  info->sample_rate = atoi(value);
                if (strcmp(field, "channels") == 0)     info->channels    = atoi(value);
                if (strcmp(field, "duration") == 0)     audio_duration    = strtod(value, NULL);
            }
        }
        free(copy);
        if (pass == 0) {
            info->has_video = video_stream >= 0;
            info->has_audio = audio_stream >= 0;
        }
    }
    free(output);

    if (Ffmpeg_ParseRational(info->fps) <= 0.0) Util_CopyString(info->fps, sizeof(info->fps), rframe_rate);
    double duration = format_duration > 0 ? format_duration : (video_duration > 0 ? video_duration : audio_duration);
    info->duration_ms = (int64_t)(duration * 1000.0);

    if (!info->has_video && !info->has_audio) {
        Error_Set("'%s' has no audio or video streams", path);
        return false;
    }
    return true;
}

bool Ffmpeg_ExtractFrame(const char *path, int64_t time_ms, int max_width, const char *out_png)
{
    char input[PATH_LEN + 8], output[PATH_LEN + 8], seek[32], filter[64];
    Ffmpeg_InputArg(input, sizeof(input), path);
    Ffmpeg_InputArg(output, sizeof(output), out_png);
    snprintf(seek, sizeof(seek), "%.3f", (double)time_ms / 1000.0);
    snprintf(filter, sizeof(filter), "scale='min(%d,iw)':-2", max_width > 0 ? max_width : 4096);

    const char *argv[] = {
        Ffmpeg_Binary(), "-nostdin", "-v", "error", "-y",
        "-ss", seek, "-i", input,
        "-frames:v", "1", "-vf", filter, "-update", "1", "-f", "image2", output, NULL
    };
    Ffmpeg_Process process;
    if (!Ffmpeg_Spawn(&process, argv, false, NULL)) return false;
    int exit_code = Ffmpeg_Wait(&process);
    if (exit_code != 0 || !Util_FileExists(out_png)) {
        Error_Set("ffmpeg could not extract a frame at %lld ms from '%s'", (long long)time_ms, path);
        return false;
    }
    return true;
}
// < INSPECTION

// > EXPORT
Ffmpeg_ExportSettings Ffmpeg_DefaultExportSettings(void)
{
    Ffmpeg_ExportSettings settings = {
        .width              = 1920,
        .height             = 1080,
        .fps                = "30",
        .video_codec        = "libx264",
        .crf                = 18,
        .preset             = "medium",
        .audio_codec        = "aac",
        .audio_bitrate_k    = 192,
        .sample_rate        = 48000,
        .max_inputs         = FFMPEG_DEFAULT_MAX_INPUTS,
        .memory_limit_mb    = 0
    };
    return settings;
}

bool Ffmpeg_ValidateExportSettings(const Ffmpeg_ExportSettings *settings)
{
    bool even_size = settings->width % 2 == 0 && settings->height % 2 == 0;
    if (settings->width < 16 || settings->height < 16 || !even_size) {
        Error_Set("export size must be even and at least 16x16 (got %dx%d)", settings->width, settings->height);
        return false;
    }
    if (Ffmpeg_ParseRational(settings->fps) <= 0.0) {
        Error_Set("invalid export fps '%s'", settings->fps);
        return false;
    }
    if (settings->crf < 0 || settings->crf > 63) {
        Error_Set("invalid crf %d (expected 0..63)", settings->crf);
        return false;
    }
    if (settings->sample_rate < 8000) {
        Error_Set("invalid sample rate %d", settings->sample_rate);
        return false;
    }
    if (settings->max_inputs < 1 || settings->max_inputs > FFMPEG_MAX_INPUTS_LIMIT) {
        Error_Set("invalid max_inputs %d (expected 1..%d)", settings->max_inputs, FFMPEG_MAX_INPUTS_LIMIT);
        return false;
    }
    if (settings->memory_limit_mb < 0) {
        Error_Set("invalid memory_limit_mb %d (0 means half of the physical memory)", settings->memory_limit_mb);
        return false;
    }
    return true;
}

// > MEMORY
int64_t Ffmpeg_ProcessMemoryMb(pid_t pid)
{
#ifdef __linux__
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/statm", (int)pid);
    FILE *file = fopen(path, "r");
    if (file == NULL) return -1;
    long long size_pages = 0, resident_pages = 0;
    int read_count = fscanf(file, "%lld %lld", &size_pages, &resident_pages);
    fclose(file);
    if (read_count != 2) return -1;
    long page = sysconf(_SC_PAGESIZE);
    return resident_pages * (page > 0 ? page : 4096) / (1024 * 1024);
#else
    (void)pid;
    return -1;
#endif
}

int64_t Ffmpeg_MemoryLimitMb(const Ffmpeg_ExportSettings *settings)
{
    if (settings->memory_limit_mb > 0) return settings->memory_limit_mb;
    long pages = sysconf(_SC_PHYS_PAGES);
    long page  = sysconf(_SC_PAGESIZE);
    if (pages <= 0 || page <= 0) return 4096;
    return (int64_t)pages * page / (1024 * 1024) / 2;
}
// < MEMORY

typedef struct {
    char    **items;
    int     count;
    int     cap;
} ArgList;

static void ArgPush(ArgList *args, const char *value)
{
    ARRAY_RESERVE_ONE(args->items, args->count, args->cap);
    args->items[args->count++] = value != NULL ? Util_StringDup(value) : NULL;
}

typedef struct {
    char    *text;
    size_t  used;
    size_t  cap;
} TextBuilder;

static void TextAppend(TextBuilder *builder, const char *fmt, ...)
{
    char piece[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(piece, sizeof(piece), fmt, args);
    va_end(args);
    size_t length = strlen(piece);
    while (builder->used + length + 1 > builder->cap) {
        builder->cap  = builder->cap == 0 ? 4096 : builder->cap * 2;
        builder->text = realloc(builder->text, builder->cap);
    }
    memcpy(builder->text + builder->used, piece, length + 1);
    builder->used += length;
}

static void SecondsText(char *out, size_t size, int64_t ms)
{
    snprintf(out, size, "%lld.%03lld", (long long)(ms / 1000), (long long)(ms % 1000));
}

// > ENVELOPE
// Per-sample gain (aeval), so fades have no steps: G * ramp in * ramp out, where p is the time
// inside the segment. Single quotes keep the commas of the expression out of the filter graph.
// The sound is made stereo first: aeval with c=same cannot negotiate a mono input into a stereo
// output (ffmpeg then produces nothing), and every caller wants stereo.
const char *Ffmpeg_MonoUpmix(const Ffmpeg_Segment *segment)
{
    return segment->channels == 1 ? "pan=stereo|c0=c0|c1=c0," : "";
}

void Ffmpeg_EnvelopeFilter(const Ffmpeg_Segment *segment, int64_t offset_ms, char *out, size_t size)
{
    out[0] = '\0';
    if (!segment->envelope) return;
    bool fade_in  = segment->fade_in_ms > 0;
    bool fade_out = segment->fade_out_ms > 0;
    if (!fade_in && !fade_out && segment->gain == 1.0f) return;

    char position[48], length[32], fade[32];
    SecondsText(fade, sizeof(fade), offset_ms);
    snprintf(position, sizeof(position), "(t+%s)", fade);
    SecondsText(length, sizeof(length), segment->end_ms - segment->start_ms);
    size_t used = (size_t)snprintf(out, size, "%saformat=channel_layouts=stereo,aeval=exprs='val(ch)*%.5f",
                                   Ffmpeg_MonoUpmix(segment), (double)segment->gain);
    if (fade_in && used < size) {
        SecondsText(fade, sizeof(fade), segment->fade_in_ms);
        used += (size_t)snprintf(out + used, size - used, "*clip(%s/%s,0,1)", position, fade);
    }
    if (fade_out && used < size) {
        SecondsText(fade, sizeof(fade), segment->fade_out_ms);
        used += (size_t)snprintf(out + used, size - used, "*clip((%s-%s)/%s,0,1)", length, position, fade);
    }
    if (used < size) snprintf(out + used, size - used, "':c=same");
}
// < ENVELOPE

static void PushHead(ArgList *args)
{
    ArgPush(args, Ffmpeg_Binary());
    const char *head[] = { "-nostdin", "-hide_banner", "-v", "error", "-y", "-progress", "pipe:1", "-nostats" };
    for (size_t i = 0; i < sizeof(head) / sizeof(head[0]); i++) ArgPush(args, head[i]);
}

static void PushVideoCodec(ArgList *args, const Ffmpeg_ExportSettings *s)
{
    char crf[16];
    snprintf(crf, sizeof(crf), "%d", s->crf);
    ArgPush(args, "-c:v"); ArgPush(args, s->video_codec);
    bool is_x26x = strcmp(s->video_codec, "libx264") == 0 || strcmp(s->video_codec, "libx265") == 0;
    if (is_x26x) {
        ArgPush(args, "-preset"); ArgPush(args, s->preset);
        ArgPush(args, "-crf");    ArgPush(args, crf);
    }
    ArgPush(args, "-pix_fmt"); ArgPush(args, "yuv420p");
}

static void PushAudioCodec(ArgList *args, const Ffmpeg_ExportSettings *s)
{
    char bitrate[16], sample_rate[16];
    snprintf(bitrate, sizeof(bitrate), "%dk", s->audio_bitrate_k);
    snprintf(sample_rate, sizeof(sample_rate), "%d", s->sample_rate);
    ArgPush(args, "-c:a"); ArgPush(args, s->audio_codec);
    ArgPush(args, "-b:a"); ArgPush(args, bitrate);
    ArgPush(args, "-ar");  ArgPush(args, sample_rate);
}

static int FinishArgs(ArgList *args, char ***out_argv)
{
    int argc = args->count;
    ArgPush(args, NULL);
    *out_argv = args->items;
    return argc;
}

// Video length of a clip after `fps` + `trim=duration=D`: frames start at k/fps and are kept
// while k/fps < D, so the clip has ceil(D * fps) frames.
static double ClipVideoSeconds(int64_t duration_ms, double fps)
{
    double frames = ceil((double)duration_ms / 1000.0 * fps - 1e-9);
    return frames / fps;
}

// Each segment becomes its own input with an accurate input seek (-ss before -i), then a
// normalizing filter chain, and all chains meet in a single concat filter.
//
// part=true writes an intermediate part of a chunked export: same video encoder, PCM audio in
// NUT (exact timestamps, no audio priming), and the audio of the last segment is padded to the
// video length so the next part starts exactly where this one's video ends.
static int BuildGraphArgs(const Ffmpeg_ExportSettings *s, const Ffmpeg_Segment *segments, int count,
                          bool part, const char *output_arg, char ***out_argv)
{
    ArgList args = { 0 };
    PushHead(&args);

    for (int i = 0; i < count; i++) {
        const Ffmpeg_Segment *segment = &segments[i];
        char start[32], duration[32], input[PATH_LEN + 8];
        SecondsText(start, sizeof(start), segment->start_ms);
        SecondsText(duration, sizeof(duration), segment->end_ms - segment->start_ms);
        Ffmpeg_InputArg(input, sizeof(input), segment->path);
        ArgPush(&args, "-ss"); ArgPush(&args, start);
        ArgPush(&args, "-t");  ArgPush(&args, duration);
        ArgPush(&args, "-i");  ArgPush(&args, input);
    }

    double fps = Ffmpeg_ParseRational(s->fps);
    TextBuilder graph = { 0 };
    for (int i = 0; i < count; i++) {
        const Ffmpeg_Segment *segment = &segments[i];
        int64_t length_ms = segment->end_ms - segment->start_ms;
        char duration[32], audio_duration[32];
        SecondsText(duration, sizeof(duration), length_ms);
        Util_CopyString(audio_duration, sizeof(audio_duration), duration);
        if (part && i == count - 1) snprintf(audio_duration, sizeof(audio_duration), "%.6f", ClipVideoSeconds(length_ms, fps));

        // Video: cut, restart timestamps, constant frame rate, letterbox to the output size.
        if (segment->has_video) {
            // trim after fps (and pad with the last frame) so each clip is exactly
            // ceil(duration * fps) frames, whatever the source frame rate is.
            TextAppend(&graph, "[%d:v:0]setpts=PTS-STARTPTS,fps=%s,tpad=stop_mode=clone:stop_duration=%s,trim=duration=%s,setpts=PTS-STARTPTS,",
                i, s->fps, duration, duration);
        } else {
            TextAppend(&graph, "color=c=black:s=%dx%d:r=%s:d=%s,", s->width, s->height, s->fps, duration);
        }
        TextAppend(&graph,
            "scale=%d:%d:force_original_aspect_ratio=decrease,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black,"
            "setsar=1,format=yuv420p[v%d];",
            s->width, s->height, s->width, s->height, i);

        // Audio: cut, resample to the common format and pad/cut to the exact segment length,
        // so every segment's audio and video have the same duration and stay in sync.
        if (segment->has_audio) {
            TextAppend(&graph, "[%d:a:0]atrim=duration=%s,asetpts=PTS-STARTPTS,%saresample=%d,", i, duration,
                       Ffmpeg_MonoUpmix(&segments[i]), s->sample_rate);
        } else {
            TextAppend(&graph, "anullsrc=channel_layout=stereo:sample_rate=%d,", s->sample_rate);
        }
        TextAppend(&graph,
            "aformat=sample_fmts=fltp:sample_rates=%d:channel_layouts=stereo,apad=whole_dur=%s,atrim=duration=%s[a%d];",
            s->sample_rate, audio_duration, audio_duration, i);
    }
    for (int i = 0; i < count; i++) TextAppend(&graph, "[v%d][a%d]", i, i);
    TextAppend(&graph, "concat=n=%d:v=1:a=1[vout][aout]", count);

    ArgPush(&args, "-filter_complex"); ArgPush(&args, graph.text);
    free(graph.text);
    ArgPush(&args, "-map"); ArgPush(&args, "[vout]");
    ArgPush(&args, "-map"); ArgPush(&args, "[aout]");
    PushVideoCodec(&args, s);
    if (part) {
        char sample_rate[16];
        snprintf(sample_rate, sizeof(sample_rate), "%d", s->sample_rate);
        ArgPush(&args, "-c:a"); ArgPush(&args, "pcm_s16le");
        ArgPush(&args, "-ar");  ArgPush(&args, sample_rate);
        ArgPush(&args, "-f");   ArgPush(&args, "nut");
    } else {
        PushAudioCodec(&args, s);
        ArgPush(&args, "-movflags"); ArgPush(&args, "+faststart");
        ArgPush(&args, "-f");        ArgPush(&args, "mp4");
    }
    ArgPush(&args, output_arg);
    return FinishArgs(&args, out_argv);
}

// > LAYERS
// The sound of one segment as [l<layer>a<item>]: exactly its length, stereo float at the output
// rate, with the clip envelope; silence when `input` is -1 (gaps, files without sound).
static void AppendSegmentSound(TextBuilder *graph, const Ffmpeg_Segment *segment, int input, int sample_rate, int layer, int item)
{
    char duration[32];
    SecondsText(duration, sizeof(duration), segment->end_ms - segment->start_ms);
    if (input >= 0) {
        char envelope[256];
        Ffmpeg_EnvelopeFilter(segment, 0, envelope, sizeof(envelope));
        // The envelope starts with the mono upmix itself.
        TextAppend(graph, "[%d:a:0]atrim=duration=%s,asetpts=PTS-STARTPTS,%s%saresample=%d,", input, duration,
                   envelope[0] ? envelope : Ffmpeg_MonoUpmix(segment), envelope[0] ? "," : "", sample_rate);
    } else {
        TextAppend(graph, "anullsrc=channel_layout=stereo:sample_rate=%d,", sample_rate);
    }
    TextAppend(graph, "aformat=sample_fmts=fltp:sample_rates=%d:channel_layouts=stereo,apad=whole_dur=%s,atrim=duration=%s[l%da%d];",
               sample_rate, duration, duration, layer, item);
}

// Unmuted layers at their volume, mixed without normalization, as [aout]; silence when all are muted.
static void AppendSoundMix(TextBuilder *graph, const Ffmpeg_Layer *layers, int layer_count, int sample_rate, int64_t total_ms)
{
    int mixed = 0;
    for (int l = 0; l < layer_count; l++) {
        if (layers[l].muted) { TextAppend(graph, "[l%da]anullsink;", l); continue; }
        TextAppend(graph, "[l%da]volume=%.4f[m%d];", l, (double)layers[l].volume, mixed++);
    }
    char total[32];
    SecondsText(total, sizeof(total), total_ms);
    if (mixed == 0) {
        TextAppend(graph, "anullsrc=channel_layout=stereo:sample_rate=%d,atrim=duration=%s[aout]", sample_rate, total);
    } else if (mixed == 1) {
        TextAppend(graph, "[m0]anull[aout]");
    } else {
        for (int m = 0; m < mixed; m++) TextAppend(graph, "[m%d]", m);
        TextAppend(graph, "amix=inputs=%d:normalize=0:duration=longest[aout]", mixed);
    }
}

// Several tracks in one run. Each track is a full-length sequence of segments (gaps have an empty
// path) concatenated into one stream; pictures are RGBA-like (yuva420p) and anything without a
// picture (gaps, audio-only clips) is transparent. The tracks are overlaid bottom to top on
// black, and the audio of every unmuted track is mixed at its volume.
static int BuildLayeredArgs(const Ffmpeg_Export *job, const char *output_arg, char ***out_argv)
{
    const Ffmpeg_ExportSettings *s = &job->settings;
    ArgList args = { 0 };
    PushHead(&args);

    // Inputs: only real segments; gaps are generated inside the graph.
    int input = 0;
    for (int l = 0; l < job->layer_count; l++) {
        for (int i = 0; i < job->layers[l].count; i++) {
            const Ffmpeg_Segment *segment = &job->layers[l].segments[i];
            if (segment->path[0] == '\0') continue;
            char start[32], duration[32], path_arg[PATH_LEN + 8];
            SecondsText(start, sizeof(start), segment->start_ms);
            SecondsText(duration, sizeof(duration), segment->end_ms - segment->start_ms);
            Ffmpeg_InputArg(path_arg, sizeof(path_arg), segment->path);
            ArgPush(&args, "-ss"); ArgPush(&args, start);
            ArgPush(&args, "-t");  ArgPush(&args, duration);
            ArgPush(&args, "-i");  ArgPush(&args, path_arg);
            input++;
        }
    }

    TextBuilder graph = { 0 };
    input = 0;
    for (int l = 0; l < job->layer_count; l++) {
        const Ffmpeg_Layer *layer = &job->layers[l];
        for (int i = 0; i < layer->count; i++) {
            const Ffmpeg_Segment *segment = &layer->segments[i];
            bool real = segment->path[0] != '\0';
            int index = real ? input++ : -1;
            char duration[32];
            SecondsText(duration, sizeof(duration), segment->end_ms - segment->start_ms);
            if (real && segment->has_video) {
                TextAppend(&graph, "[%d:v:0]setpts=PTS-STARTPTS,fps=%s,tpad=stop_mode=clone:stop_duration=%s,trim=duration=%s,setpts=PTS-STARTPTS,"
                    "scale=%d:%d:force_original_aspect_ratio=decrease,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black,setsar=1,format=yuva420p[l%dv%d];",
                    index, s->fps, duration, duration, s->width, s->height, s->width, s->height, l, i);
            } else {
                TextAppend(&graph, "color=c=black@0.0:s=%dx%d:r=%s:d=%s,format=yuva420p,setsar=1[l%dv%d];", s->width, s->height, s->fps, duration, l, i);
            }
            AppendSegmentSound(&graph, segment, real && segment->has_audio ? index : -1, s->sample_rate, l, i);
        }
        for (int i = 0; i < layer->count; i++) TextAppend(&graph, "[l%dv%d][l%da%d]", l, i, l, i);
        TextAppend(&graph, "concat=n=%d:v=1:a=1[l%dv][l%da];", layer->count, l, l);
    }

    // Pictures: black canvas, then each track on top of the ones below.
    char total[32];
    SecondsText(total, sizeof(total), job->total_ms);
    TextAppend(&graph, "color=c=black:s=%dx%d:r=%s:d=%s,format=yuva420p,setsar=1[c0];", s->width, s->height, s->fps, total);
    for (int l = 0; l < job->layer_count; l++) {
        TextAppend(&graph, "[c%d][l%dv]overlay=format=auto:eof_action=pass[c%d];", l, l, l + 1);
    }
    TextAppend(&graph, "[c%d]format=yuv420p[vout];", job->layer_count);

    // Sound: unmuted tracks at their volume, mixed without normalization.
    AppendSoundMix(&graph, job->layers, job->layer_count, s->sample_rate, job->total_ms);

    ArgPush(&args, "-filter_complex"); ArgPush(&args, graph.text);
    free(graph.text);
    ArgPush(&args, "-map"); ArgPush(&args, "[vout]");
    ArgPush(&args, "-map"); ArgPush(&args, "[aout]");
    PushVideoCodec(&args, s);
    PushAudioCodec(&args, s);
    ArgPush(&args, "-movflags"); ArgPush(&args, "+faststart");
    ArgPush(&args, "-f");        ArgPush(&args, "mp4");
    ArgPush(&args, output_arg);
    return FinishArgs(&args, out_argv);
}

// > AUDIO ONLY
// Sound files by extension: no picture is decoded or encoded, one ffmpeg run, never in parts.
typedef struct {
    const char  *extension;
    const char  *muxer;
    const char  *codec;
    bool        bitrate;    // Lossy: uses audio_bitrate
} AudioFormat;

static const AudioFormat AUDIO_FORMATS[] = {
    { ".mp3",  "mp3",  "libmp3lame", true  },
    { ".m4a",  "ipod", "aac",        true  },
    { ".opus", "ogg",  "libopus",    true  },
    { ".ogg",  "ogg",  "libvorbis",  true  },
    { ".flac", "flac", "flac",       false },
    { ".wav",  "wav",  "pcm_s16le",  false },
};

static const AudioFormat *AudioFormatOf(const char *path)
{
    size_t length = strlen(path);
    for (size_t f = 0; f < sizeof(AUDIO_FORMATS) / sizeof(AUDIO_FORMATS[0]); f++) {
        size_t ext = strlen(AUDIO_FORMATS[f].extension);
        if (length > ext && strcasecmp(path + length - ext, AUDIO_FORMATS[f].extension) == 0) return &AUDIO_FORMATS[f];
    }
    return NULL;
}

bool Ffmpeg_IsAudioOutput(const char *path)
{
    return AudioFormatOf(path) != NULL;
}

bool Ffmpeg_ExportHasPicture(const Ffmpeg_Export *job)
{
    for (int i = 0; i < job->segment_count; i++) if (job->segments[i].has_video) return true;
    for (int l = 0; l < job->layer_count; l++) {
        for (int i = 0; i < job->layers[l].count; i++) if (job->layers[l].segments[i].has_video) return true;
    }
    return false;
}

// A plain sequence is one layer at full volume.
static const Ffmpeg_Layer *SoundLayers(const Ffmpeg_Export *job, Ffmpeg_Layer *single, int *count)
{
    if (job->layer_count > 0) { *count = job->layer_count; return job->layers; }
    *single = (Ffmpeg_Layer){ .segments = job->segments, .count = job->segment_count, .volume = 1.0f };
    *count  = 1;
    return single;
}

static int SoundInputCount(const Ffmpeg_Export *job)
{
    Ffmpeg_Layer single;
    int count = 0, inputs = 0;
    const Ffmpeg_Layer *layers = SoundLayers(job, &single, &count);
    for (int l = 0; l < count; l++) {
        for (int i = 0; i < layers[l].count; i++) inputs += layers[l].segments[i].path[0] != '\0' && layers[l].segments[i].has_audio;
    }
    return inputs;
}

static int BuildAudioArgs(const Ffmpeg_Export *job, const AudioFormat *format, const char *output_arg, char ***out_argv)
{
    const Ffmpeg_ExportSettings *s = &job->settings;
    Ffmpeg_Layer single;
    int layer_count = 0;
    const Ffmpeg_Layer *layers = SoundLayers(job, &single, &layer_count);
    ArgList args = { 0 };
    PushHead(&args);

    for (int l = 0; l < layer_count; l++) {
        for (int i = 0; i < layers[l].count; i++) {
            const Ffmpeg_Segment *segment = &layers[l].segments[i];
            if (segment->path[0] == '\0' || !segment->has_audio) continue;
            char start[32], duration[32], path_arg[PATH_LEN + 8];
            SecondsText(start, sizeof(start), segment->start_ms);
            SecondsText(duration, sizeof(duration), segment->end_ms - segment->start_ms);
            Ffmpeg_InputArg(path_arg, sizeof(path_arg), segment->path);
            ArgPush(&args, "-vn");
            ArgPush(&args, "-ss"); ArgPush(&args, start);
            ArgPush(&args, "-t");  ArgPush(&args, duration);
            ArgPush(&args, "-i");  ArgPush(&args, path_arg);
        }
    }

    TextBuilder graph = { 0 };
    int input = 0;
    for (int l = 0; l < layer_count; l++) {
        const Ffmpeg_Layer *layer = &layers[l];
        for (int i = 0; i < layer->count; i++) {
            const Ffmpeg_Segment *segment = &layer->segments[i];
            bool sound = segment->path[0] != '\0' && segment->has_audio;
            AppendSegmentSound(&graph, segment, sound ? input++ : -1, s->sample_rate, l, i);
        }
        for (int i = 0; i < layer->count; i++) TextAppend(&graph, "[l%da%d]", l, i);
        TextAppend(&graph, "concat=n=%d:v=0:a=1[l%da];", layer->count, l);
    }
    AppendSoundMix(&graph, layers, layer_count, s->sample_rate, job->total_ms);

    char bitrate[16], sample_rate[16];
    snprintf(bitrate, sizeof(bitrate), "%dk", s->audio_bitrate_k);
    snprintf(sample_rate, sizeof(sample_rate), "%d", s->sample_rate);
    ArgPush(&args, "-filter_complex"); ArgPush(&args, graph.text);
    free(graph.text);
    ArgPush(&args, "-map"); ArgPush(&args, "[aout]");
    ArgPush(&args, "-c:a"); ArgPush(&args, format->codec);
    if (format->bitrate) { ArgPush(&args, "-b:a"); ArgPush(&args, bitrate); }
    ArgPush(&args, "-ar"); ArgPush(&args, sample_rate);
    if (strcmp(format->muxer, "ipod") == 0) { ArgPush(&args, "-movflags"); ArgPush(&args, "+faststart"); }
    ArgPush(&args, "-f"); ArgPush(&args, format->muxer);
    ArgPush(&args, output_arg);
    return FinishArgs(&args, out_argv);
}
// < AUDIO ONLY

static int LayeredInputCount(const Ffmpeg_Export *job)
{
    int inputs = 0;
    for (int l = 0; l < job->layer_count; l++) {
        for (int i = 0; i < job->layers[l].count; i++) inputs += job->layers[l].segments[i].path[0] != '\0';
    }
    return inputs;
}
// < LAYERS

// > CHUNKS
static int ChunkCount(const Ffmpeg_Export *job)
{
    if (job->layer_count > 0 || AudioFormatOf(job->output_path) != NULL) return 1;
    int size = job->settings.max_inputs > 0 ? job->settings.max_inputs : FFMPEG_DEFAULT_MAX_INPUTS;
    return (job->segment_count + size - 1) / size;
}

static void ChunkRange(const Ffmpeg_Export *job, int chunk, int *first, int *count)
{
    int size = job->settings.max_inputs > 0 ? job->settings.max_inputs : FFMPEG_DEFAULT_MAX_INPUTS;
    *first = chunk * size;
    *count = job->segment_count - *first < size ? job->segment_count - *first : size;
}

static void PartPath(const Ffmpeg_Export *job, int chunk, char *out, size_t size)
{
    snprintf(out, size, "%s.part-%03d.nut", job->output_path, chunk + 1);
}

static void ListPath(const Ffmpeg_Export *job, char *out, size_t size)
{
    snprintf(out, size, "%s.part-list.txt", job->output_path);
}

static int64_t ChunkDurationMs(const Ffmpeg_Export *job, int chunk)
{
    int first = 0, count = 0;
    ChunkRange(job, chunk, &first, &count);
    int64_t total = 0;
    for (int i = first; i < first + count; i++) total += job->segments[i].end_ms - job->segments[i].start_ms;
    return total;
}

// Exact video length of a part: the sum of its clips' frame-rounded lengths. The join needs it
// because NUT shifts timestamps by the encoder delay and only estimates the file duration.
static double ChunkVideoSeconds(const Ffmpeg_Export *job, int chunk)
{
    int first = 0, count = 0;
    ChunkRange(job, chunk, &first, &count);
    double fps = Ffmpeg_ParseRational(job->settings.fps);
    double total = 0;
    for (int i = first; i < first + count; i++) total += ClipVideoSeconds(job->segments[i].end_ms - job->segments[i].start_ms, fps);
    return total;
}

// One step for a short timeline; otherwise one step per chunk plus the final join.
int Ffmpeg_ExportStepCount(const Ffmpeg_Export *job)
{
    int chunks = ChunkCount(job);
    return chunks <= 1 ? 1 : chunks + 1;
}

// The concat demuxer list: one `file '<url>'` line per part (quotes escaped as '\'') followed
// by its exact `duration`, so each part starts exactly where the previous one's video ends.
static char *BuildPartList(const Ffmpeg_Export *job)
{
    TextBuilder list = { 0 };
    TextAppend(&list, "ffconcat version 1.0\n");
    for (int chunk = 0; chunk < ChunkCount(job); chunk++) {
        char path[PATH_LEN + 32];
        PartPath(job, chunk, path, sizeof(path));
        TextAppend(&list, "file 'file:");
        for (const char *c = path; *c != '\0'; c++) {
            if (*c == '\'') TextAppend(&list, "'\\''");
            else            TextAppend(&list, "%c", *c);
        }
        TextAppend(&list, "'\nduration %.6f\n", ChunkVideoSeconds(job, chunk));
    }
    return list.text;
}

int Ffmpeg_BuildExportStepArgs(const Ffmpeg_Export *job, int step, char ***out_argv)
{
    char final_part[PATH_LEN + 8], final_arg[PATH_LEN + 16];
    snprintf(final_part, sizeof(final_part), "%s.part", job->output_path);
    Ffmpeg_InputArg(final_arg, sizeof(final_arg), final_part);

    const AudioFormat *audio = AudioFormatOf(job->output_path);
    if (audio != NULL)         return BuildAudioArgs(job, audio, final_arg, out_argv);
    if (job->layer_count > 0)  return BuildLayeredArgs(job, final_arg, out_argv);
    int chunks = ChunkCount(job);
    if (chunks <= 1) return BuildGraphArgs(&job->settings, job->segments, job->segment_count, false, final_arg, out_argv);

    if (step < chunks) {
        int first = 0, count = 0;
        ChunkRange(job, step, &first, &count);
        char part[PATH_LEN + 32], part_arg[PATH_LEN + 40];
        PartPath(job, step, part, sizeof(part));
        Ffmpeg_InputArg(part_arg, sizeof(part_arg), part);
        return BuildGraphArgs(&job->settings, job->segments + first, count, true, part_arg, out_argv);
    }

    // Join: video parts are copied (same encoder and settings), PCM audio is encoded once.
    char list[PATH_LEN + 32], list_arg[PATH_LEN + 40];
    ListPath(job, list, sizeof(list));
    Ffmpeg_InputArg(list_arg, sizeof(list_arg), list);
    ArgList args = { 0 };
    PushHead(&args);
    ArgPush(&args, "-f");    ArgPush(&args, "concat");
    ArgPush(&args, "-safe"); ArgPush(&args, "0");
    ArgPush(&args, "-i");    ArgPush(&args, list_arg);
    ArgPush(&args, "-map");  ArgPush(&args, "0:v:0");
    ArgPush(&args, "-map");  ArgPush(&args, "0:a:0");
    ArgPush(&args, "-c:v");  ArgPush(&args, "copy");
    PushAudioCodec(&args, &job->settings);
    ArgPush(&args, "-movflags"); ArgPush(&args, "+faststart");
    ArgPush(&args, "-f");        ArgPush(&args, "mp4");
    ArgPush(&args, final_arg);
    return FinishArgs(&args, out_argv);
}

static void RemoveParts(const Ffmpeg_Export *job)
{
    char path[PATH_LEN + 32];
    for (int chunk = 0; chunk < ChunkCount(job); chunk++) {
        PartPath(job, chunk, path, sizeof(path));
        unlink(path);
    }
    ListPath(job, path, sizeof(path));
    unlink(path);
}
// < CHUNKS

void Ffmpeg_FreeArgs(char **argv, int argc)
{
    for (int i = 0; i < argc; i++) free(argv[i]);
    free(argv);
}

static void ReadLogTail(const char *path, char *out, size_t size)
{
    out[0] = '\0';
    char *text = Util_ReadFile(path, NULL);
    if (text == NULL) return;
    size_t length = strlen(text);
    while (length > 0 && (text[length - 1] == '\n' || text[length - 1] == '\r')) text[--length] = '\0';
    const char *tail = length > 400 ? text + length - 400 : text;
    Util_CopyString(out, size, tail);
    free(text);
}

typedef void (*Progress_Callback)(const Ffmpeg_Export *job, void *user);

// Runs one ffmpeg command of the export. While it runs, the sentinel checks every 250 ms that
// ffmpeg's resident memory stays under the limit, and stops it cleanly if not, before the
// system runs out of memory and kills processes at random.
static bool RunStep(Ffmpeg_Export *job, char **argv, int64_t offset_ms, bool report, Progress_Callback on_progress, void *user)
{
    Ffmpeg_Process process;
    const char *log_path = job->log_path[0] != '\0' ? job->log_path : NULL;
    if (!Ffmpeg_Spawn(&process, (const char *const *)argv, true, log_path)) {
        Util_CopyString(job->error, sizeof(job->error), Error_Get());
        job->state = EFfmpeg_Export_Failed;
        return false;
    }

    // -progress writes key=value lines; out_time_us is the encoded position.
    char line[512];
    size_t line_used = 0;
    char chunk[1024];
    int64_t over_limit_mb = 0;
    for (;;) {
        if (job->cancel) {
            kill(process.pid, SIGTERM);
            break;
        }
        int64_t memory_mb = Ffmpeg_ProcessMemoryMb(process.pid);
        if (memory_mb > job->peak_memory_mb) job->peak_memory_mb = memory_mb;
        if (memory_mb > job->memory_limit_mb) {
            over_limit_mb = memory_mb;
            kill(process.pid, SIGKILL);
            break;
        }
        struct pollfd poll_fd = { .fd = process.out_fd, .events = POLLIN };
        int ready = poll(&poll_fd, 1, 250);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) break;
        if (ready == 0) continue;
        ssize_t got = read(process.out_fd, chunk, sizeof(chunk));
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        for (ssize_t i = 0; i < got; i++) {
            char c = chunk[i];
            if (c != '\n' && line_used + 1 < sizeof(line)) { line[line_used++] = c; continue; }
            line[line_used] = '\0';
            line_used = 0;
            long long us = 0;
            if (report && sscanf(line, "out_time_us=%lld", &us) == 1 && us >= 0) {
                job->done_ms = offset_ms + us / 1000;
                if (on_progress != NULL) on_progress(job, user);
            }
        }
    }
    int exit_code = Ffmpeg_Wait(&process);

    if (job->cancel) {
        Util_CopyString(job->error, sizeof(job->error), "export cancelled");
        job->state = EFfmpeg_Export_Cancelled;
        return false;
    }
    if (over_limit_mb > 0) {
        snprintf(job->error, sizeof(job->error),
            "export stopped: ffmpeg used %lld MB, over the %lld MB memory limit. "
            "Lower [export] max_inputs (now %d) or raise memory_limit_mb",
            (long long)over_limit_mb, (long long)job->memory_limit_mb, job->settings.max_inputs);
        job->state = EFfmpeg_Export_Failed;
        return false;
    }
    if (exit_code != 0) {
        char tail[512] = "";
        if (log_path != NULL) ReadLogTail(log_path, tail, sizeof(tail));
        snprintf(job->error, sizeof(job->error), "ffmpeg failed (exit %d)%s%s", exit_code, tail[0] ? ": " : "", tail);
        job->state = EFfmpeg_Export_Failed;
        return false;
    }
    return true;
}

// Blocking export. Writes to "<output>.part" and renames on success, so a failed or cancelled
// export never leaves a broken file under the requested name. Timelines with more entries than
// `max_inputs` are rendered in parts that are joined at the end, so memory stays bounded.
bool Ffmpeg_RunExport(Ffmpeg_Export *job, Progress_Callback on_progress, void *user)
{
    job->state          = EFfmpeg_Export_Running;
    job->done_ms        = 0;
    job->error[0]       = '\0';
    job->peak_memory_mb = 0;
    if (job->layer_count > 0) {
        // Every layer covers the whole length.
        job->total_ms = 0;
        for (int i = 0; i < job->layers[0].count; i++) job->total_ms += job->layers[0].segments[i].end_ms - job->layers[0].segments[i].start_ms;
        if (AudioFormatOf(job->output_path) == NULL && LayeredInputCount(job) > FFMPEG_MAX_INPUTS_LIMIT) {
            snprintf(job->error, sizeof(job->error), "a layered export uses at most %d clips (this one has %d)", FFMPEG_MAX_INPUTS_LIMIT, LayeredInputCount(job));
            job->state = EFfmpeg_Export_Failed;
            return false;
        }
    } else {
        job->total_ms = 0;
        for (int i = 0; i < job->segment_count; i++) job->total_ms += job->segments[i].end_ms - job->segments[i].start_ms;
    }

    if (job->segment_count == 0 && job->layer_count == 0) {
        Util_CopyString(job->error, sizeof(job->error), "nothing to export: the timeline is empty");
        job->state = EFfmpeg_Export_Failed;
        return false;
    }
    if (AudioFormatOf(job->output_path) != NULL && SoundInputCount(job) > FFMPEG_MAX_INPUTS_LIMIT) {
        snprintf(job->error, sizeof(job->error), "a sound export uses at most %d pieces with sound (this one has %d)", FFMPEG_MAX_INPUTS_LIMIT, SoundInputCount(job));
        job->state = EFfmpeg_Export_Failed;
        return false;
    }
    if (!Ffmpeg_ValidateExportSettings(&job->settings)) {
        Util_CopyString(job->error, sizeof(job->error), Error_Get());
        job->state = EFfmpeg_Export_Failed;
        return false;
    }
    job->memory_limit_mb = Ffmpeg_MemoryLimitMb(&job->settings);

    char part_path[PATH_LEN + 8];
    snprintf(part_path, sizeof(part_path), "%s.part", job->output_path);
    int chunks = ChunkCount(job);
    int steps  = Ffmpeg_ExportStepCount(job);
    if (chunks > 1) RemoveParts(job);   // Left behind by an export that was killed
    if (chunks > 1) {
        char *list = BuildPartList(job);
        char list_path[PATH_LEN + 32];
        ListPath(job, list_path, sizeof(list_path));
        bool written = Util_WriteFileAtomic(list_path, list, strlen(list));
        free(list);
        if (!written) {
            Util_CopyString(job->error, sizeof(job->error), Error_Get());
            job->state = EFfmpeg_Export_Failed;
            return false;
        }
    }

    bool ok = true;
    int64_t offset_ms = 0;
    for (int step = 0; step < steps && ok; step++) {
        job->step       = step + 1;
        job->step_count = steps;
        char **argv = NULL;
        int argc = Ffmpeg_BuildExportStepArgs(job, step, &argv);
        bool is_join = chunks > 1 && step == chunks;
        ok = RunStep(job, argv, offset_ms, !is_join, on_progress, user);
        Ffmpeg_FreeArgs(argv, argc);
        if (chunks > 1 && step < chunks) offset_ms += ChunkDurationMs(job, step);
    }
    if (chunks > 1) RemoveParts(job);
    if (!ok) {
        unlink(part_path);
        return false;
    }

    if (rename(part_path, job->output_path) != 0) {
        snprintf(job->error, sizeof(job->error), "cannot rename '%s': %s", part_path, strerror(errno));
        unlink(part_path);
        job->state = EFfmpeg_Export_Failed;
        return false;
    }
    job->done_ms = job->total_ms;
    if (on_progress != NULL) on_progress(job, user);
    job->state = EFfmpeg_Export_Done;
    return true;
}

static pthread_t EXPORT_THREAD;
static bool      EXPORT_THREAD_ALIVE = false;

static void *ExportThreadMain(void *data)
{
    Ffmpeg_RunExport((Ffmpeg_Export *)data, NULL, NULL);
    return NULL;
}

// One background export at a time (the GUI only needs one).
bool Ffmpeg_StartExportThread(Ffmpeg_Export *job)
{
    if (EXPORT_THREAD_ALIVE) {
        Error_Set("an export is already running");
        return false;
    }
    job->state  = EFfmpeg_Export_Running;
    job->cancel = false;
    if (pthread_create(&EXPORT_THREAD, NULL, ExportThreadMain, job) != 0) {
        Error_Set("cannot start export thread");
        job->state = EFfmpeg_Export_Failed;
        return false;
    }
    EXPORT_THREAD_ALIVE = true;
    return true;
}

void Ffmpeg_JoinExportThread(Ffmpeg_Export *job)
{
    (void)job;
    if (!EXPORT_THREAD_ALIVE) return;
    pthread_join(EXPORT_THREAD, NULL);
    EXPORT_THREAD_ALIVE = false;
}

void Ffmpeg_FreeExport(Ffmpeg_Export *job)
{
    free(job->segments);
    job->segments = NULL;
    job->segment_count = 0;
    for (int l = 0; l < job->layer_count; l++) free(job->layers[l].segments);
    free(job->layers);
    job->layers = NULL;
    job->layer_count = 0;
}
// < EXPORT
