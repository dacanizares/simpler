# Architecture

Project files are the *source code* of a video; FFmpeg is its *compiler*. The application is
a small engine that edits those files, a CLI and a GUI that call the engine, and a player.

```text
          +---------+     +----------+
          |  cli.c  |     |  gui.c   |  raylib + imKairos (only file that includes imKairos)
          +----+----+     +----+-----+
               |               |   \
               v               v    v
        +-----------------------------+   +-----------+
        | engine                      |   | player.c  |  threads + ffmpeg pipes,
        | project.c  media.c  block.c |   +-----+-----+  one instance per player
        | timeline.c  ini.c  util.c   |         |
        | source.c  frames.c          |         |
        | viewport.c layout.c         |         |
        | workspace.c                 |         |
        +--------------+--------------+         |
                       |                        |
                       v                        v
                 +-----------+          +---------------+
                 | ffmpeg.c  |--------->| ffmpeg/ffprobe|  subprocesses, argv only
                 +-----------+          +---------------+
                       |
                       v
               project directory (INI files, workspace/ for the GUI layout)
```

## Modules

| File | Responsibility |
|---|---|
| `util.c` | Per-thread error message, strings, IDs, time parsing, paths, atomic file writes, directory listing, SHA-256 |
| `ini.c` | INI document that keeps every line (comments and unknown keys survive saves) |
| `media.c` | Media INIs, import (reference or copy), relink, refresh, move, thumbnails |
| `moves.c` | `moves.ini`: log of media file moves, replayed on other computers (state in `cache/moves-local.ini`) |
| `tag.c` | Project tag list (`project.ini [tags]`) and the tags applied to each media |
| `block.c` | Block INIs and operations: create, rename, duplicate, trim, split, delete, reference counts |
| `timeline.c` | Timeline INIs, entry operations, duration, timestamp resolution, segment list for export |
| `project.c` | Create/open/reload a project directory, validation, change signature, passkey check |
| `ffmpeg.c` | Subprocess spawning, ffprobe parsing, frame extraction, export compiler and runner (parts, memory sentinel) |
| `source.c` | What a player shows (media, block, timeline): segments, time resolution, blocks from A/B ranges |
| `peaks.c` | Waveform peaks of a media's sound (1 byte per 10 ms) cached in `cache/peaks/` for the compositor |
| `frames.c` | Exact frame index from packet timestamps, shared background cache, frame info text |
| `viewport.c` | Player picture placement: fit, zoom, pan, crop (pure math) |
| `layout.c` | Monitors, desktop/canvas coordinates, monitor matching, layouts and slots (pure geometry) |
| `workspace.c` | Workspace files: windows, players, monitors, layouts, presets, validation |
| `player.c` | Threaded playback of a segment list; independent instances (see [playback.md](playback.md)) |
| `x11win.c` | X11 fullscreen over several monitors for desktop mode (Xlib apart from raylib headers) |
| `cli.c` | Argument parsing and output for every engine operation |
| `gui.c` | imKairos windows (library, inspector, timeline, players, workspace panel), docking, desktop mode, dialogs |
| `fsr.h` | AMD FidelityFX FSR 1 (EASU, RCAS) as GLSL shaders for player pictures; included only by `gui.c` |
| `main.c` | `video gui ...` opens the GUI, anything else is the CLI |

The engine (`util ini media block timeline project ffmpeg source frames peaks viewport layout
workspace`) does not depend on raylib and is linked on its own into `bin/test_engine`. The GUI
feeds monitor geometry and mouse positions into `layout.c` and `viewport.c`, so all of that math
is tested without a display.

## Decisions

- **Filesystem is the source of truth.** `Project` is an in-memory cache. Every operation saves
  immediately with atomic replacement. `Project_Reload` throws the cache away and re-reads the
  directory; the GUI polls a cheap signature (names + mtimes of all INIs) every second and reloads
  on external changes. There is no undo stack: use Git, the format is designed for it.
- **IDs, not paths, link things.** Blocks reference media IDs, timelines reference block IDs.
  Relinking changes one `file=` line.
- **Never discard data silently.** Unreadable files are reported and left untouched. Deleting a
  block that timelines use is refused unless explicitly forced. Removing an entry never deletes
  its block. Removing media never deletes the media file.
- **Blocks are shared; edits on one use fork.** `block trim` changes the definition (and so every
  use). Timeline-entry trims and splits fork a new block when the block is used elsewhere, so
  other occurrences never change. A split of a single-use entry cuts in place (no orphan blocks).
- **No intermediate media.** Blocks are text; export reads the original files directly. The only
  exception is the export of long timelines in parts: temporary `OUTPUT.part-NNN.nut` files next
  to the output, always deleted, to keep ffmpeg's memory bounded (see [ffmpeg.md](ffmpeg.md)).
- **Integer milliseconds** everywhere in the model. Frame rates stay rational strings.
- **No shell.** All subprocesses are argv arrays (see [ffmpeg.md](ffmpeg.md)).
- **Errors** are returned as `false` plus a message in a per-thread buffer (`Error_Get()`), so
  background threads cannot overwrite the GUI's message.
- **Workspace apart from the project.** Window placement, players and layouts live in
  `workspace/` ([workspace.md](workspace.md)), never in media, block or timeline files, so
  arranging the screen never changes the video. The GUI keeps saved state in `Workspace` and
  runtime state (imKairos window, player, texture) in its own table, matched by window id.
- **imKairos usage.** Standard controls (buttons, inputs, menus/overlays, grid layout) are imKairos'
  (github.com/equilaterus/imKairos), unchanged, in the `3rd/imKairos` submodule. The video image, scrub
  bar and timeline are drawn with raylib directly. Dialogs disable the controls behind them by setting imKairos' "window action in
  progress" flag, which every imKairos control already respects.

## Extending

- **Nested blocks:** a block could reference another block instead of a media (`block=` instead of
  `media=`); resolution would recurse in `Timeline_BuildSegments`/`Timeline_Resolve`, which already
  flatten everything into source segments.
- **More tracks, transitions, titles:** new timeline sections (`[track.2]`, `[transition.0003]`)
  compiled into extra filter graph chains; the plain-text model does not need to change.
