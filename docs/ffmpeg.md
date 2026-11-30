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
| Different sample rates / channel counts | `aresample` + `aformat` to stereo fltp at the output rate |
| Missing audio tracks | `anullsrc` silence of the same length replaces `[i:a]` |
| Missing video tracks | `color=black` of the same length replaces `[i:v]` |
| A/V sync | every clip's audio is padded/trimmed to exactly its video length, so `concat` never drifts |
| Non-keyframe cuts | input `-ss` before `-i` decodes from the previous keyframe and drops frames up to the exact start; everything is re-encoded |
| Repeated blocks | each entry is an independent input, so the same block can appear any number of times |

Each entry opens its own decoder. This keeps the graph simple and exact; very long timelines (hundreds of entries)
use more memory and a long `-filter_complex` argument (Linux limits one argument to 128 KiB,
roughly 250 entries). A stream-copy fast path is not implemented: correctness over speed.

## Progress, cancellation, errors

- `-progress pipe:1 -nostats` makes ffmpeg print `out_time_us=...` lines; progress is
  `out_time / timeline duration`.
- Output goes to `OUTPUT.part` and is renamed only when ffmpeg exits with 0. Cancellation sends
  `SIGTERM`, waits for ffmpeg, and deletes the partial file.
- stderr is written to `cache/export.log`; on failure its last lines are included in the error.
- The CLI checks the final file with ffprobe before reporting success.
