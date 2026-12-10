# Project format

A project is a directory of plain-text INI files. The files are the source of truth: the
editor and the CLI only read and write them. Anything that can write text files (a shell
script, a text editor, an AI agent) can create or change a project, without the application.

```text
my-video/
  project.ini           project settings
  media/                one INI per source file (the media itself may live anywhere)
    cam001.ini
    camera01.mp4        optional: media copied into the project
  blocks/               one INI per block
    scene01.ini
  timelines/            one INI per timeline
    main.ini
  albums/               ordered collections of media (created with the first album)
    trip.ini
  moves.ini             log of media file moves, replayed on other computers (below)
  cache/                generated (thumbnails, export log, moves state of this computer); safe to delete
  export/               default export location
  .gitignore            ignores cache/ and export/
```

Media files are never modified, copied or deleted by the application. They move only when the user
moves one (`media move`, or **Move / rename file** in the editor), and when another computer
replays those moves from `moves.ini` (below): always rename(2) on the same disk, never overwriting.

## INI syntax

```ini
; comment            # also a comment
[section]
key=value
```

- One `key=value` per line. Keys and values are trimmed; values are literal (no quotes, no escapes).
- A line that is not blank, a comment, a `[section]` or `key=value` makes the file unreadable.
  Unreadable files are reported by `video project validate` and are never rewritten.
- When the application saves a file it rewrites only the keys it owns. Comments, blank lines and
  unknown keys are kept, so it is safe to annotate files by hand.
- Files are written atomically (temporary file + rename).
- Times are **integer milliseconds**. Text encoding is UTF-8.

## IDs

Media, block and timeline IDs use only `A-Z a-z 0-9 _ - .`, are 1–63 characters, and do not
start with `.` or `-`. IDs are what other files reference, so renaming or moving a media file
never breaks a project: only `file=` changes.

- Media and block IDs come from the `id=` key, not from the file name. File names are free,
  but `<id>.ini` is the convention and what the application creates.
- A timeline's ID is its file name without `.ini` (`timelines/main.ini` is timeline `main`).

## project.ini

```ini
[project]
name=My video
version=1
default_timeline=main
passkey_salt=52bf237c186607f887760ec09e6101a2
passkey_sha256=c2fb9a3f8a2349bfb3065c5a0e7de9cb7f15b512cc17f60ae12dda39cd10c7cf

[tags]
interview=Entrevista
broll=B roll
```

| Key | Required | Meaning |
|---|---|---|
| `name` | no | Display name (defaults to the directory name) |
| `version` | no | Format version, currently `1` |
| `default_timeline` | no | Timeline opened first (defaults to `main`) |
| `passkey_salt`, `passkey_sha256` | no | The GUI passkey, as lowercase hex `sha256(salt + ":" + passkey)`. Without them the passkey is `123`. Written by `video project passkey OLD NEW` |

`[tags]` is the project's tag list, one `id=name` per tag in display order. The ID follows the
ID rules and is what media files reference; the name is free text (defaults to the ID).

The passkey is checked by the GUI before it loads anything. It is a lock against opening the
project by accident in the editor, not encryption: the files stay plain text and the CLI does not
ask for it.

`project.ini` must exist: it is how a directory is recognised as a project.

## media/*.ini

```ini
[media]
id=cam001
file=camera01.mp4

[video]
width=1920
height=1080
fps=30000/1001
codec=h264
duration_ms=120000

[audio]
codec=aac
sample_rate=48000
channels=2
```

| Section | Key | Meaning |
|---|---|---|
| `[media]` | `id` | **Required.** Stable media ID |
| `[media]` | `file` | **Required.** Path of the media file: relative to the `media/` directory, or absolute |
| `[media]` | `tags` | Comma-separated tag IDs from `project.ini [tags]` (e.g. `interview,broll`). An invalid ID makes the file unreadable; an ID not in `[tags]` is kept and reported by validate |
| `[video]` | `width`, `height` | Frame size in pixels |
| `[video]` | `fps` | Frame rate as reported by ffprobe (rational such as `30000/1001`, or a number) |
| `[video]` | `codec` | Codec name (informational) |
| `[video]` | `duration_ms` | Media duration; blocks are validated against it |
| `[audio]` | `codec`, `sample_rate`, `channels` | Audio stream description |
| `[audio]` | `duration_ms` | Duration of audio-only files (no `[video]` section) |

- A missing `[audio]` section means the file has no audio: exports use silence for it.
- A missing `[video]` section means the file has no video: exports use black frames for it.
- The technical sections are written by ffprobe on import (`video import`, `video media refresh`).
  A hand-written media INI can contain only `[media]`: the next time the project is opened (any
  CLI command, or the GUI), the file is probed and the sections are added to the INI.
- The application stores files inside the project directory as relative paths and files outside
  it as absolute paths.
- A media whose file does not exist is *missing*: it still loads, blocks still reference it, and
  `validate`, `media list` and the GUI report it. Fix it with `video media relink ID PATH`.

## blocks/*.ini

```ini
[block]
id=scene01
name=Walking
media=cam001
start_ms=12000
end_ms=18500
tags=interview
```

| Key | Required | Meaning |
|---|---|---|
| `id` | yes | Block ID |
| `name` | no | Display name (defaults to the ID) |
| `media` | yes | Media ID |
| `start_ms` | yes | Start in the source media, inclusive |
| `end_ms` | yes | End in the source media, exclusive; must be `> start_ms` and `<= duration_ms` |
| `tags` | no | Comma-separated tag IDs from `project.ini [tags]`, as for media. Pieces split or forked from a block keep its tags |

A block is a reference to a range of a source file. Creating, splitting or trimming blocks never
renders video.

## timelines/*.ini

```ini
[timeline]
name=Main video

[sequence]
0001=intro
0002=scene01
0003=scene02
0004=scene01
0005=ending

[export]
width=1920
height=1080
fps=30
codec=libx264
crf=18
preset=medium
audio_codec=aac
audio_bitrate=192
sample_rate=48000
```

`[sequence]` is the ordered list of block references. Keys are numbers; entries play in
ascending numeric key order (equal keys keep file order). The application renumbers them
`0001, 0002, ...` when it saves, so scripts can append with any larger number (for example
`9999=ending`) or leave gaps. The same block may appear any number of times. Entries contain only
block IDs: block data is never copied into timelines.

`[sequence]` is the **main** track: blocks one after the other, without gaps, each playing its
video and audio together.

### Tracks

A timeline can have more tracks, stacked by priority:

```ini
[timeline]
name=Main video
tracks=titles,main,music     ; priority order, first on top

[track.titles]
name=Titles
volume=1.0
muted=false
0001=logo@0                  ; BLOCK@START_MS: the block starts at that timeline time
0002=credits@95000

[track.music]
name=Music
volume=0.6
0001=song@0 fade_in=2000 fade_out=4000
```

- `tracks=` lists the track IDs in priority order; `main` is the `[sequence]`. Without `tracks=`
  the timeline has only `main` (the format of older projects). A `[track.<id>]` section that is
  not listed is kept and added below the listed tracks; `main` is added at the bottom if missing.
- Clips of the other tracks are placed freely: `NNNN=BLOCK@START_MS`. Keys are renumbered on save;
  clips of a track must not overlap (the editor and CLI refuse it; in a hand-written file the
  later clip is skipped and `validate` reports it). Gaps are empty.
- A clip may carry a sound envelope after its start, separated by spaces:
  `0003=voice_04@18300 fade_in=300 fade_out=1500 gain=0.8`. `fade_in` / `fade_out` are
  milliseconds (linear, from and to silence, at the clip's edges; together at most the clip's
  length), `gain` is 0..4 (default 1). The envelope is applied while playing and exporting; media
  files are never changed. Any other option makes the file unreadable (it is never dropped).
- `[track.<id>]` keys: `name`, `volume` (0..2, default 1), `muted` (default false). `main` may
  have a `[track.main]` section for these keys only.
- The timeline lasts until the end of its longest track.
- Export: a higher track covers the tracks below wherever it has a clip with a picture; gaps and
  audio-only clips (MP3) are transparent; the bottom is black. The audio of every unmuted track
  is mixed at its volume. A layered timeline is exported in one ffmpeg run of at most 200 clips.

| `[export]` key | Default | Meaning |
|---|---|---|
| `width`, `height` | 1920, 1080 | Output size (even numbers). Sources are scaled to fit and letterboxed |
| `fps` | 30 | Output frame rate (number or rational such as `30000/1001`) |
| `codec` | libx264 | FFmpeg video encoder |
| `crf` | 18 | Quality (0–63; lower is better). Used with libx264/libx265 |
| `preset` | medium | x264/x265 speed preset |
| `audio_codec` | aac | FFmpeg audio encoder |
| `audio_bitrate` | 192 | Audio bitrate in kbit/s |
| `sample_rate` | 48000 | Output sample rate; output audio is always stereo |
| `max_inputs` | 16 | Entries per ffmpeg run (1–200). Longer timelines are exported in parts and joined |
| `memory_limit_mb` | 0 | Stop the export if ffmpeg uses more memory; 0 = half of the physical memory |

All `[export]` keys are optional. `max_inputs` and `memory_limit_mb` are only written when they
differ from the default (or were already in the file).

## albums/*.ini

```ini
[album]
name=Road trip
order=1

[items]
0001=song_one
0002=block:chorus
0003=song_two
```

An album is an ordered list of media IDs and blocks (`block:<id>`, a piece of a media), like a folder or a music album. Its ID is the file
name without `.ini`. `order` places it among the albums (lower first, then by ID). `[items]` keys
are numbers, played in ascending order and renumbered on save, like a timeline `[sequence]`; a
media can be in any number of albums, more than once. Deleting an album never touches its media.
A media in an album cannot be removed from the library; renaming a media updates the albums. A
block in an album is deleted only with `--force`, which also takes it out of the albums.

## Validation

`video project validate` (exit code 3 when problems are found) reports:

- unreadable INI files,
- missing media files,
- duplicate media or block IDs,
- media tagged with a tag that is not in `project.ini [tags]`,
- blocks with unknown media, negative or reversed ranges, or ranges past the media end,
- timeline entries that reference unknown blocks,
- album items that reference unknown media or blocks,
- blocks tagged with a tag that is not in `project.ini [tags]`,
- invalid export settings, and a `default_timeline` that does not exist.

Export refuses timelines with any of these problems in their entries.

## Example: generating a project from a script

```sh
mkdir -p demo/media demo/blocks demo/timelines
printf '[project]\nname=Demo\n' > demo/project.ini
printf '[media]\nid=cam\nfile=/footage/cam.mp4\n' > demo/media/cam.ini
printf '[block]\nid=a\nmedia=cam\nstart_ms=0\nend_ms=2000\n' > demo/blocks/a.ini
printf '[block]\nid=b\nmedia=cam\nstart_ms=5000\nend_ms=6500\n' > demo/blocks/b.ini
printf '[timeline]\nname=Main\n[sequence]\n1=a\n2=b\n3=a\n' > demo/timelines/main.ini
video -C demo project validate       # also fills in cam's technical metadata
video -C demo export main demo.mp4
```

## moves.ini (media file moves)

Every media file move is appended to `moves.ini`, which travels with the project. A copy of the
project on another computer, whose heavy library is still where it was, replays the moves it has
not run yet when the editor opens the project (or with `video media moves apply`), so the library
never has to be copied again.

```ini
; Media file moves, in order (video media move, or Move / rename file in the editor).
[move.1]
time=2026-12-09T17:12:36
media=red
from=footage/red.mp4
to=sorted/red final.mp4
```

| Key | Meaning |
|---|---|
| `[move.N]` | One move; N counts up from 1 and gives the order. Do not renumber |
| `time` | When it was made (local time) |
| `media` | The media ID at that time (for reading only) |
| `from`, `to` | Relative to the project folder, or absolute when outside it |

How far the log ran on each computer is kept in `cache/moves-local.ini`, in a section named after
the computer's `/etc/machine-id` (copying the project with its cache to another computer does not
mark anything done there):

```ini
[2a4bf382f3e84a7c94423e4777c6585d]
host=fedora
applied=3                     ; move.1..move.3 are done here
done=5                        ; done out of order (marked by hand)
entry.1=moved here 2026-12-09T17:12:36
```

Each entry is also checked on disk, so deleting the cache is safe. In log order, an entry is:

| State | When | What happens |
|---|---|---|
| done | already ran here, or the file is already at `to` (or a later entry moved it on) | nothing |
| pending | the file is at `from` and `to` is free | renamed to `to` (folders are created) |
| CONFLICT | there are files at both places | nothing; the user keeps one, then Retry or Mark done |
| MISSING | the file is at neither place | nothing; the user brings the file, or marks it done |
| FAILED | the rename failed (another disk, permissions) | nothing; never copied automatically |

`cache/moves-report.txt` lists the entries that need the user and every media whose file is
missing. The editor opens a dialog with them (and the file manager on the first conflict).
