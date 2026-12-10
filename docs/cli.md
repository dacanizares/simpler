# Command-line interface

```text
video [-C PROJECT_DIR] COMMAND [ARGS]
```

Every editing operation is available here, and the GUI calls the same engine functions. Each
command loads the project from disk, applies one change, saves it, and exits, so commands can be
mixed freely with hand edits and with a running GUI (which reloads external changes
automatically).

**Project lookup:** `-C DIR` (or `--project DIR`), else the `VIDEO_PROJECT` environment variable,
else the nearest directory containing `project.ini`, searching upward from the current directory.

**Times** are integer milliseconds (`12500`) or clock time (`0:12.5`, `1:02:03.250`).
**Positions** in timelines are 1-based, as shown by `timeline inspect`.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | Success |
| 1 | Operation failed: not found, invalid value, refused operation, I/O error |
| 2 | Usage error: unknown command or option, wrong arguments |
| 3 | `project validate` or `workspace validate` found problems |
| 4 | Export failed or was cancelled (Ctrl+C) |

Errors go to stderr as `video: <message>`.

## Project

| Command | Description |
|---|---|
| `project create DIR [--name NAME]` | Create the directory layout, `project.ini` and an empty `main` timeline |
| `project info` | Counts, default timeline, unreadable files |
| `project validate` | Check every reference (see [project-format.md](project-format.md#validation)) |
| `project passkey OLD NEW` | Change the passkey the GUI asks for when opening the project (default `123`). Only a salted hash is stored |

## Media

| Command | Description |
|---|---|
| `import FILE... [--copy] [--id ID]` | Probe and add media. By default the file is referenced where it is; `--copy` copies it into `media/`. `--id` only with one file. Importing an already imported file prints the existing entry |
| `media list [--tag TAG]` | One line per media (only those with TAG if given); missing files are marked `MISSING`, tags are shown as `tags=a,b` |
| `media tag ID TAG...` | Apply tags to a media. The tags must exist (`tag create`) |
| `media untag ID TAG...` | Take tags off a media |
| `media info ID` | All fields as `key=value` |
| `media relink ID PATH` | Point a media ID at a moved/renamed file (metadata is refreshed; blocks keep working) |
| `media refresh ID` | Re-run ffprobe and update the technical sections |
| `media replace ID PATH [--force]` | Use another file for the media (a better encode, for example). Blocks keep their times; refused when a block would end past the new file, unless `--force`. The old file is not touched |
| `media rename ID NEW_ID` | Change the media ID: `media/NEW_ID.ini` (comments kept), blocks and workspace/preset players follow |
| `media move ID PATH` | Move or rename the media file on disk and update `file=` (of every media of that file). PATH is relative to the project (or absolute); a folder, or a path ending in `/`, keeps the file name. Same disk only, never overwrites. Logged in `moves.ini` |
| `media moves [list\|apply\|done N]` | The moves log on this computer: `list` the state of each move (exit 3 when some are pending or need the user), `apply` replays the pending ones (renames only) and writes `cache/moves-report.txt` (exit 3 on conflicts or missing files), `done N` marks move N done here |
| `media scan [DIR]` | Import every media file (video and audio extensions) under DIR, default the project folder, recursively; skips `cache/`, `export/`, `workspace/`, hidden entries and files already imported |
| `media find-missing` | Relink each missing media to the one file with the same name inside the project folder (exit 3 when some stay missing) |
| `media remove ID` | Delete the media INI (never the media file). Refused while blocks use it |
| `media thumb ID [TIME] [OUT.png]` | Extract a frame (cached in `cache/thumbs/`); prints the PNG path |

Media IDs are derived from file names (`My Camera 01.MP4` → `my_camera_01`) and made unique.

## Tags

| Command | Description |
|---|---|
| `tag list` | Project tags: ID, number of media using it, name |
| `tag create ID [--name NAME]` | Add a tag to `project.ini [tags]` |
| `tag rename ID NAME` | Change the display name (the ID stays) |
| `tag delete ID [--force]` | Remove a tag. Refused while media use it; `--force` first takes it off those media |

## Blocks

| Command | Description |
|---|---|
| `block create MEDIA ID START END [--name NAME]` | New block; times are source-media times |
| `block tag ID TAG...` / `block untag ID TAG...` | Apply / take off project tags, as for media |
| `block list [--tag TAG]` | Blocks (with their tags), optionally only those with TAG |
| `block replace ID NEW_ID` | Use block NEW_ID instead of ID in every compositor entry |
| `block list` / `block info ID` | Show blocks and how many timeline entries use them |
| `block rename ID NAME` | Change the display name |
| `block duplicate ID NEW_ID` | Independent copy |
| `block trim ID START END` | Change the range. Affects **every** timeline entry using the block |
| `block split ID AT [FIRST SECOND]` | Create two new blocks `[start, AT)` and `[AT, end)`. `AT` is a source time. The original block is not changed. Default IDs: `ID_a`, `ID_b` |
| `block from-range TYPE ID A B [--name NAME]` | Blocks from the range `[A, B)` of a `media`, `block` or `timeline` (times of that source): one block, or one per timeline entry crossed. The source does not change. IDs `<base>_ab` |
| `block delete ID [--force]` | Delete the definition. Refused while timelines use it; `--force` also removes those entries |

## Albums

| Command | Effect |
|---|---|
| `album create ID [--name NAME]` | New album (an ordered collection of media), placed after the others |
| `album list` / `album show ID` | Albums in their order / one album's items |
| `album add ID ITEM...` | Append media IDs, or blocks written `block:ID`, to the album |
| `album remove ID POS` / `album move ID FROM TO` | Take an item out / reorder (1-based) |
| `album rename ID NAME` / `album position ID POS` | Display name / place among the albums (1 = first) |
| `album delete ID` | Delete the album file; its media stay |

## Timelines

| Command | Description |
|---|---|
| `timeline create ID [--name NAME]` | New empty timeline `timelines/ID.ini` |
| `timeline list` | All timelines with entry counts and durations |
| `timeline inspect ID` | Entries with timeline start, source start and length, plus export settings |
| `timeline append ID BLOCK...` | Add references at the end |
| `timeline insert ID POS BLOCK` | Insert before `POS` (`POS` = count+1 appends) |
| `timeline remove ID POS` | Remove the reference; the block definition stays |
| `timeline move ID FROM TO` | Reorder: the entry at `FROM` ends up at `TO` |
| `timeline duplicate ID POS` | Repeat an entry right after itself |
| `timeline split ID POS OFFSET` | Split one entry; `OFFSET` is relative to the entry start. If the block is used elsewhere, two new blocks are created; if this is its only use, it is cut in place plus one new block |
| `timeline trim ID POS START END` | Set one entry's source range. A block used elsewhere is forked into a new block (`ID_t`), so other occurrences do not change |
| `timeline resolve ID TIME` | Which entry, block, media file and source time play at `TIME` |
| `timeline set ID KEY VALUE` | `name` or an export setting: `width height fps codec crf preset audio_codec audio_bitrate sample_rate max_inputs memory_limit_mb` |
| `timeline delete ID` | Delete the timeline file (blocks remain) |
| `timeline track ID add [TRACK] [--name NAME]` | New empty track on top (highest priority); default ids `track01`, `track02`, ... |
| `timeline track ID move TRACK POS` | Change a track's priority: 1 = top, it covers the tracks below |
| `timeline track ID set TRACK name\|volume\|muted VALUE` | Track name, volume (0..2), mute |
| `timeline track ID remove TRACK [--force]` | Remove a track (`main` cannot be removed); `--force` also drops its clips |
| `timeline clip ID add TRACK BLOCK START` | Place a block on a track at timeline time START (not on `main`); refused if it would overlap |
| `timeline clip ID move TRACK N START [TO_TRACK]` / `remove TRACK N` | Move or remove clip N (1-based, in time order); with `TO_TRACK` it goes to that track (not `main`) with its fades and gain |
| `timeline clip ID set TRACK N fade_in\|fade_out\|gain VALUE` | Clip sound envelope: fade in/out length (time), gain 0..4 (1 = unchanged). Fades together may not be longer than the clip. Nothing is rendered: it is one line of text |
| `timeline clip ID trim TRACK N SRC_START SRC_END` | New source range for clip N; the sound stays where it was in time (trimming the start moves the clip start by the same amount). A block used elsewhere is forked (`ID_t`); fades are shortened to fit |
| `timeline clip ID split TRACK N OFFSET` | Cut clip N in two at `OFFSET` from its start: the fade in stays on the first part, the fade out on the second, both keep the gain. Blocks are forked or cut as for `timeline split` |

## Export

```text
video export TIMELINE [OUTPUT] [--width W] [--height H] [--fps F] [--crf N] [--preset P]
             [--max-inputs N] [--memory-limit MB] [--dry-run]
```

- Default output: `export/TIMELINE.mp4`, or `export/TIMELINE.mp3` when no entry or clip has a
  picture. Options override the timeline's `[export]` section for this run only.
- An OUTPUT ending in `.mp3 .m4a .opus .ogg .flac .wav` exports only the sound (all tracks mixed,
  clip fades and gains applied), in one ffmpeg run without decoding any picture. `audio_bitrate`
  applies to mp3, m4a, opus and ogg; `sample_rate` to all.
- Progress is printed to stderr. Ctrl+C cancels: ffmpeg is stopped and no output file is left.
- The result is written to `OUTPUT.part` and renamed when ffmpeg succeeds, then checked with
  ffprobe before success is reported.
- Timelines with more than `--max-inputs` entries (default 16) are exported in parts that are
  joined at the end, so memory stays bounded (see [ffmpeg.md](ffmpeg.md#long-timelines-parts)).
- `--memory-limit MB` stops ffmpeg cleanly if its resident memory goes over MB (default: half of
  the physical memory). The export then fails with exit code 4 and a message; nothing is left.
- The success line reports how many ffmpeg runs were used and their peak memory.
- `--dry-run` prints the ffmpeg arguments, one per line, without running them. An export in parts
  prints `# step K of N` before each command.
- The ffmpeg log is kept in `cache/export.log`.

## Frames

```text
video frame TYPE ID TIME
```

Prints the exact frame at `TIME` of a `media`, `block` or `timeline` as INI text, the same text
the GUI copies with **Copy info** (format in [player.md](player.md#frame-information)). The frame
number comes from the media's real timestamps, so it is exact for variable frame rates.

## Workspace

The GUI's windows, players, monitors and layouts ([workspace-format.md](workspace-format.md)).
These commands edit the files; an open editor reloads them within a second.

| Command | Description |
|---|---|
| `workspace show` | One line per monitor and window |
| `workspace validate` | Unknown sources, invalid A/B, unknown monitors/layouts/slots; exit 3 when problems are found |
| `workspace layouts` | Built-in and custom layouts with their slots |
| `workspace add-player TYPE ID [--id ID] [--at TIME] [--mode compact\|edit] [--monitor ID] [--slot SLOT] [--volume V] [--sound] [--a TIME --b TIME] [--no-repeat]` | New player window showing a media, block or timeline. It starts muted and repeating (A..B, or the whole source): `--sound` unmutes it, `--no-repeat` turns repeat off |
| `workspace remove WINDOW_ID` | Remove a window (its file is deleted) |
| `workspace set KEY VALUE` | `name`, `desktop_mode`, `restore_playback` |
| `workspace monitor ID KEY VALUE` | `name`, `layout`, `enabled`, `x`, `y`, `width`, `height` |
| `workspace preset list` / `save [NAME]` / `load NAME` | Named snapshots in `workspace/presets/NAME/`; `save` without a name uses the next free `preset01`, `preset02`, ...; `load` replaces the active workspace. Both make NAME the current preset (`preset=` in `workspace show`) |
| `workspace preset rename NAME NEW` / `delete NAME` | Rename or delete a preset (the current preset follows a rename and is cleared on delete) |

`--preset NAME` on `show`, `validate`, `add-player`, `remove`, `set` and `monitor` works on that
preset instead of the active workspace.

## GUI

`video gui [PROJECT_DIR]` opens the graphical editor. It asks for the project's passkey
(default `123`) before loading it; a wrong passkey leaves the project closed. `VIDEO_PASSKEY=...`
supplies it without the dialog (tests, scripts); it is checked the same way. See the [README](../README.md#gui),
[player.md](player.md) and [workspace.md](workspace.md).

## Example session

```sh
video project create my-video && cd my-video
video import ~/footage/camera01.mp4 ~/footage/camera02.mp4
video media list
video block create camera01 intro 0 4000 --name "Intro"
video block create camera02 scene01 12000 18500 --name "Walking"
video block split scene01 15000                 # scene01_a, scene01_b
video timeline append main intro scene01_b scene01_a intro
video timeline move main 4 1
video timeline inspect main
video project validate
video export main
```
