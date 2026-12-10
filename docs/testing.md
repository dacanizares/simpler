# Testing

```sh
make test       # build, then run tst/run_tests.sh
make test-gui   # optional GUI smoke test (needs a display; run after make test)
make test-acceptance   # final acceptance scenario (needs a display; run after make test)
```

Requirements: `ffmpeg` and `ffprobe` in `PATH`. Everything is generated under `tst/work/`
(git-ignored, recreated on every run). Set `TEST_WORK_DIR` to use another location.

## What runs

1. **Fixtures** generated with FFmpeg `lavfi` sources:
   - `cam one.mp4`: 640×360 @ 30 fps, 440 Hz stereo 48 kHz, 6 s (name with a space)
   - `cam2.mp4`: 1280×720 @ 25 fps, mono 44.1 kHz, 5 s
   - `bars no audio.mp4`: portrait 360×640 @ 24 fps, **no audio**, 4 s
   - `red.mp4` (with a 300 Hz tone) and `blue.mp4` (no audio): solid colours for content checks
2. **`bin/test_engine`** (`tst/test_engine.c`): INI parsing/serialization and comment
   preservation, path and time helpers, project creation and lookup, hand-written media,
   block create/duplicate/rename/trim/split and their validation, timeline ordering, duration,
   timestamp resolution, move/duplicate/remove, fork-on-trim of shared blocks, in-place split of
   single-use blocks, persistence round trip, external edits and reload, sequence key ordering,
   validation of missing media, duplicate IDs, unknown blocks and unreadable files.
3. **`bin/test_player`** (`tst/test_player.c`): headless playback of a 3-segment timeline from
   two files: first frame, seek accuracy, colour of the frame per segment, frame stepping
   forward/back, seek past the end, real-time playthrough duration, monotonic timestamps.
4. **CLI workflow** in a project path containing spaces, a quote and brackets: import (reference
   and `--copy`), metadata extraction, thumbnails, block operations and their error exit codes,
   timeline operations, `resolve`, multiple timelines, `-C`, `--dry-run`.
5. **Export verification with ffprobe/ffmpeg:**
   - codec, size, frame rate, sample rate, channels;
   - exact frame count and duration with blocks from three sources with different resolutions,
     frame rates, aspect ratios and sample rates, a block without audio, and a repeated block;
   - audio duration equals video duration;
   - **content**: average colour of frames at given timestamps (red / blue / red);
   - **audio placement**: tone where the source has audio, silence (< -60 dB) for blocks without
     audio, and the tone returning after them.
   - **clip envelopes**: fade in/out levels, gain -6 dB, a mono source at full level on both
     sides, split/trim/fork of track clips, unknown clip options kept; sound-only exports (FLAC,
     MP3, M4A, Opus, WAV) have no picture and the timeline's length.
   - **Audacity import** (`tst/test_import_aup3.py`, needs python3): writes a small `.aup3` the
     way Audacity does (SQLite, binary XML, float blocks) with a fade baked into the samples, a
     recording without a source file, a pasted copy and a muted track; checks the references,
     the measured fade, the single FLAC extraction, validation and export.
6. **Missing media and relink**: validate exits 3, `media list` shows MISSING, export is refused,
   relink keeps the ID and restores validity.
7. **External edits**: hand-edited block range is used; hand-added sequence entry is used; hand
   comments survive application saves; a block and timeline written from scratch validate and
   export; a reference to an unknown block is detected.
8. **Cancellation**: SIGINT during export exits 4 and leaves no output or `.part` file; ffmpeg
   does not outlive a killed editor (`PR_SET_PDEATHSIG`).
9. **Export safety**: a timeline exported in parts (`--max-inputs 1` and `2`) has the same frame
   count, durations, colours, audio placement and A/V sync as a single run, regular frame
   timestamps across the joins, and no leftover parts; the memory sentinel (`--memory-limit 1`)
   stops the export with exit 4 and a message.
10. **Frames and A/B blocks**: exact frame numbers for constant and variable frame rate files
    (`vfr.mp4`), timeline times resolved to their media, `block from-range` on media and across
    timeline entries, and the export of those blocks.
11. **Workspace CLI**: players, monitors, layouts (built-in and hand-written), presets, validation
    of a player with an unknown source (kept, not dropped), comments in hand-written files
    surviving saves.

`bin/test_engine` also covers the viewport math (fit modes, crop, zoom at a point, pan),
monitor geometry (negative coordinates, stacked monitors, a window smaller than requested,
matching and recovery of monitors), layouts and slots, sources, blocks from ranges, and the
workspace round trip with presets and validation. `bin/test_player` covers independent players,
volume and mute, A/B loops at 1× and 2×, duplication and resource release.

## GUI smoke test

`make test-gui` opens the editor on the test project with an empty workspace and runs a scripted
session: the default windows are created, the timeline plays, a second player opens on the
selected block, A/B is marked with repeat, and the main monitor gets the `grid_2x2` layout with
the windows docked. It saves a screenshot (`tst/work/gui.png`) and checks the workspace files:
the default player shows the timeline, the second player has its A/B repeat, the timeline window
is linked to its player, and the front player is docked in the first slot. Then, with **Copy
into project** on, it imports a WAV and the Audacity session written by `make test`, and checks
that both are copied into `media/`, that the session became the current compositor and that the
toggle is saved in the workspace. On that compositor it checks the editing UX through the same
functions the mouse and keys use: selecting a clip leaves the playhead, `Esc` puts a dragged
playhead back, a move without snap is exact and a snapped move lands on another clip's edge
(with its guide), `A`/`Ctrl+D` move a clip by a frame / a ms (an overlap is refused), `W`/`S`
change its track, `E`/`Q` jump to clip edges, and closing after those changes opens the
confirmation dialog instead of quitting. Snap targets and frame arithmetic are unit tested
in `tst/test_engine.c` (`TestSnap`).

`make test` fails if any check fails; output lists every check as `ok` or `FAIL`.

## Acceptance scenario

`make test-acceptance` (`tst/run_acceptance.sh`) runs the 26-step scenario of the workspace
specification on the test project, with the real monitors:

1. GUI session 1 (`VIDEO_GUI_ACCEPTANCE=1`) scripts steps 1–23: desktop mode over the monitors,
   a different layout per monitor, three players docked on both monitors and playing together,
   Edit mode, stepping to an exact frame, copying its info (checked on the clipboard), A/B with
   repeat, duplicating the looping player, editing the copy while the original keeps looping
   (wraps counted), crop and zoom, volumes and mute, a block from A/B appended to the timeline,
   timeline zoom, windows moved between monitors, save, close. It writes the state it saved
   to `tst/work/acceptance.txt.expect`.
2. GUI session 2 (`VIDEO_GUI_ACCEPTANCE=2`) reopens the project and compares what it restored
   (players, positions, loops, crops, zoom, volumes, mute, modes, sources, docking, slot
   geometry, monitor layouts, block, timeline, timeline zoom, desktop mode) with that file.
3. The edited timeline is exported with the CLI and its duration checked; checksums prove the
   media files did not change.

The report is `tst/work/acceptance.txt`. With one monitor, step 2–3 fails (it needs two).

`VIDEO_GUI_SHOT=shot.png bin/video gui PROJECT` (developer aid) selects the first clip of a layered
track, saves a screenshot of the window after about five seconds (waveforms are built
meanwhile) and quits. It reads the framebuffer, so it works with the screen locked. Set
`XDG_CONFIG_HOME` to a scratch folder so the last opened project is not replaced, and
`VIDEO_PASSKEY` (the project's passkey) so no prompt waits for it. With
`VIDEO_GUI_SHOT_DRAG=TRACK,INDEX,TO_TRACK,MS` that clip is shot mid-drag, held by its start at
time MS over lane TO_TRACK (ghost, guides and the position label), e.g. `bell,1,voice,7003`.

