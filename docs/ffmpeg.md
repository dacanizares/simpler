# FFmpeg integration

FFmpeg and FFprobe are used as **command-line subprocesses** (`src/ffmpeg.c`). Nothing links
against libav*. Set `FFMPEG` / `FFPROBE` to use other executables.

## Safe subprocesses

- Every command is an `argv` array passed to `execvp()` after `fork()`. No shell is involved, so
  file names with spaces, quotes, `$`, `;` or newlines cannot change the command.
- Input and output paths are passed as `file:<path>`, so names containing `:` are not read as
  protocols (`http:`, `concat:` ...) and names starting with `-` are not read as options.
- Filter graphs never contain file names: every file is a separate `-i` input.
- stdin is `/dev/null`; stdout is a pipe when the caller reads data (probe output, raw frames,
  progress); stderr goes to `/dev/null` or a log file. Pipes are `O_CLOEXEC`.

## Inspection

```text
ffprobe -v error -show_entries format=duration:stream=...:stream_disposition=attached_pic -of flat file:PATH
```

The first video stream that is not cover art and the first audio stream are used. The frame rate
is `avg_frame_rate` (falls back to `r_frame_rate`), stored as the rational ffprobe reports.

## Thumbnails and frames

```text
ffmpeg -ss T -i file:PATH -frames:v 1 -vf "scale='min(W,iw)':-2" -update 1 -f image2 file:OUT.png
```

Thumbnails are cached as `cache/thumbs/<media>_<ms>_w<width>.png`, written to a temporary name
and renamed. The GUI generates them on a background thread.

## Export pipeline

A timeline is compiled into one ffmpeg command (`Ffmpeg_BuildExportArgs`). Use
`video export TIMELINE --dry-run` to see it. For each timeline entry *i*:

```text
-ss START -t DURATION -i file:SOURCE                       (accurate input seek per entry)

[i:v:0]setpts=PTS-STARTPTS,fps=FPS,
       tpad=stop_mode=clone:stop_duration=D,trim=duration=D,setpts=PTS-STARTPTS,
       scale=W:H:force_original_aspect_ratio=decrease,pad=W:H:(ow-iw)/2:(oh-ih)/2:color=black,
       setsar=1,format=yuv420p[vi];
[i:a:0]atrim=duration=D,asetpts=PTS-STARTPTS,aresample=SR,
       aformat=sample_fmts=fltp:sample_rates=SR:channel_layouts=stereo,
       apad=whole_dur=D,atrim=duration=D[ai];
...
[v0][a0][v1][a1]...concat=n=N:v=1:a=1[vout][aout]
```

followed by `-c:v libx264 -preset P -crf C -pix_fmt yuv420p -c:a aac -b:a B -ar SR -movflags +faststart`.

How the requirements are met:

| Concern | Handling |
|---|---|
| Different resolutions / aspect ratios | `scale` with `force_original_aspect_ratio=decrease` + centred `pad`, `setsar=1` |
| Different frame rates, VFR sources | `fps` converts each clip to the output rate using real timestamps |
| Exact clip length | `trim` after `fps`, plus `tpad` (clones the last frame) for sources that end early: each clip is exactly `round(D × fps)` frames |
| Different sample rates / channel counts | `aresample` + `aformat` to stereo fltp at the output rate; a mono source is first copied to both sides at full level (`pan=stereo\|c0=c0\|c1=c0`; ffmpeg's own upmix would put it at -3 dB), as Audacity and other editors play it. The player does the same |
| Missing audio tracks | `anullsrc` silence of the same length replaces `[i:a]` |
| Missing video tracks | `color=black` of the same length replaces `[i:v]` |
| A/V sync | every clip's audio is padded/trimmed to exactly its video length, so `concat` never drifts |
| Non-keyframe cuts | input `-ss` before `-i` decodes from the previous keyframe and drops frames up to the exact start; everything is re-encoded |
| Repeated blocks | each entry is an independent input, so the same block can appear any number of times |

Each entry opens its own decoder, and ffmpeg keeps every decoder open for the whole run: memory
grows with the number of entries (measured about 30 MB per entry at 1080p, 72 entries 3.4 GB).
The `-filter_complex` argument also grows (Linux limits one argument to 128 KiB). Long timelines
are therefore exported in parts. A stream-copy fast path is not implemented: correctness over speed.

### Clip envelopes (fades and gain)

A clip with `fade_in`, `fade_out` or `gain` gets, right after its `atrim,asetpts`:

```text
aformat=channel_layouts=stereo,aeval=exprs='val(ch)*G*clip((t+O)/FI,0,1)*clip((L-(t+O))/FO,0,1)':c=same
```

`L` is the clip length, `O` the offset the stream starts at (0 in the export; the seek position
inside the clip in the player, whose decoder applies the same filter before any tempo change).
`aeval` works per sample, so the ramps have no steps; the media file is never changed. The
`aformat` comes first because `aeval` with `c=same` cannot turn a mono input into the stereo the
callers ask for (ffmpeg then outputs nothing).

### Sound-only export

An output ending in `.mp3 .m4a .opus .ogg .flac .wav` is a sound file: each piece with sound is
an input opened with `-vn` (no picture is decoded), the sound chains are the ones above, each
track is concatenated and the tracks mixed (`amix=normalize=0`) at their volume, then encoded with
`libmp3lame`, `aac` (`ipod` muxer), `libopus`, `libvorbis`, `flac` or `pcm_s16le`. It is one run,
never in parts (sound decoders are small: a 4 s test uses about 60 MB, against 1.2 GB for the same
timeline as 1080p video); at most 200 pieces with sound.

### Long timelines: parts

When a timeline has more than `max_inputs` entries (`[export]`, default 16), the export runs in
steps (`video export ... --dry-run` prints them):

1. Every group of `max_inputs` entries is compiled with the graph above into
   `OUTPUT.part-NNN.nut`: video with the final encoder and settings, audio as `pcm_s16le`.
   The last clip's audio of each part is padded to that clip's frame-rounded video length, as
   `concat` does for every clip but the last.
2. `OUTPUT.part-list.txt` lists the parts for the concat demuxer, each with its exact
   `duration` (the sum of its clips' `ceil(D × fps) / fps`). NUT shifts timestamps by the
   encoder delay and only estimates durations, so without it every join would leave a gap.
3. `ffmpeg -f concat -safe 0 -i file:OUTPUT.part-list.txt -c:v copy -c:a aac ...` joins them
   into `OUTPUT.part`: video is copied (encoded once), audio is encoded once, so there are no
   AAC priming gaps at the joins.

Parts and the list are temporary: they are deleted when the export ends (success, failure or
cancellation) and before an export to the same output starts (after a hard kill). The result has
the same frame count, durations, picture and sync as a single run; tests compare both. Memory is
bounded by `max_inputs` (240 entries at 1080p: 16 runs, peak 1.9 GB).

### Memory sentinel

While any export step runs, `Ffmpeg_RunExport` polls ffmpeg's resident memory
(`/proc/<pid>/statm`) every 250 ms. Above `memory_limit_mb` (default: half of the physical RAM)
ffmpeg is stopped and the export fails with a message naming the usage, the limit and what to
change, instead of the system running out of memory and killing processes at random.
`RLIMIT_AS` is not used because x264 reserves much more virtual memory than it touches.

## Progress, cancellation, errors

- `-progress pipe:1 -nostats` makes ffmpeg print `out_time_us=...` lines; progress is
  `out_time / timeline duration`.
- Output goes to `OUTPUT.part` and is renamed only when every step exits with 0. Cancellation sends
  `SIGTERM`, waits for ffmpeg, and deletes the partial file.
- stderr is written to `cache/export.log`; on failure its last lines are included in the error.
- The CLI checks the final file with ffprobe before reporting success.
