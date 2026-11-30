# Flat Video Editor

A minimal, non-destructive video editor where a video project is a folder of plain-text INI
files. The project files are the *source code* of a video and FFmpeg is its *compiler*.

- **Media** are referenced, never modified or duplicated.
- **Blocks** are named ranges of a media file: a few lines of text, no rendering.
- **Timelines** are ordered lists of block IDs. A project can have many.
- **Export** compiles a timeline into one FFmpeg command and produces an H.264/AAC MP4.

Everything works from the command line, from the GUI, or by editing the files with a text
editor, a script or an AI agent. The GUI reloads external changes automatically.

Written in C99 with [raylib](https://www.raylib.com) and
[Broky's Toolkit](https://github.com/Broky-s-Toolkit/broky) for the GUI. FFmpeg and FFprobe are
used as subprocesses.

## Build

Requirements: a C compiler, `make`, raylib 5.5 (found via `pkg-config`, see
[lib/raylib](lib/raylib/README.md) for other options), and `ffmpeg` + `ffprobe` in `PATH`.

```sh
make            # builds bin/video
make test       # unit, player and functional tests (generates fixtures with ffmpeg)
make test-gui   # optional: opens the GUI, plays a timeline, saves a screenshot
make run PROJECT=path/to/project
export PATH="$PWD/bin:$PATH"   # so the examples below can call `video`
```

## Quick start (CLI)

```sh
video project create my-video && cd my-video
video import ~/footage/camera01.mp4 ~/footage/camera02.mp4
video block create camera01 intro 0 4000 --name Intro
video block create camera02 walk 12000 18500 --name Walking
video timeline append main intro walk intro
video timeline move main 3 1
video timeline inspect main
video export main                    # -> export/main.mp4
```

The same project, as files:

```ini
; blocks/walk.ini
[block]
id=walk
name=Walking
media=camera02
start_ms=12000
end_ms=18500

; timelines/main.ini
[timeline]
name=Main
[sequence]
0001=intro
0002=intro
0003=walk
```

## GUI

```sh
video gui my-video
```

```text
+----------------------------------------------------------------+
| File  Edit  Media  Timeline  Export  Window          project    |
+-----------+-------------------------------+--------------------+
| Library   | * player001 - timeline main   | Inspector          |
| media     |   picture, A/B, frame number  | Block/Media/       |
| blocks    |   transport, volume, speed    | Timeline           |
+-----------+-------------------------------+--------------------+
| Timeline - main: Split Remove Duplicate Add Block Zoom          |
| ruler / entries / playhead / A-B of its player                  |
+----------------------------------------------------------------+
| status                                              position    |
+----------------------------------------------------------------+
```

Every panel is a window: move it by its title bar, resize it from its bottom edge, **Max** fills
the monitor. **Window** opens more players and toggles panels and the Workspace panel
(monitors, layouts, desktop mode, presets). The arrangement is saved in `workspace/` and restored
next time ([docs/workspace.md](docs/workspace.md)).

- **Import**: Media > Import, or drop files on the window. Drop a folder to open it as a project.
- **Players**: up to 10, each with its own source, volume, mute, speed and A/B repeat. Clicking a
  media or block in the library loads it into the active player (title marked `*`). Players
  switch between **Compact** and **Edit** mode on their title bar; **Dup** copies one
  ([docs/player.md](docs/player.md)).
- **Make blocks**: in a player mark **A** (`I`) and **B** (`O`), press **Blocks** (`B`). For a
  timeline player it makes one block per entry the range crosses; the source does not change.
- **Exact frames**: the player shows the real frame number; **Copy info** (`Ctrl+C`) copies the
  frame's media, timestamp and index as text.
- **View**: wheel zooms at the cursor, right/middle drag pans, double click resets, **Crop** shows
  part of the picture. Only the view changes.
- **Assemble**: drag a block from the library into the timeline, or select it and press
  **Append**. Drag entries to reorder. Drag an entry's left/right edge to trim it.
- **Edit**: click the ruler or an entry to move the playhead (it drives the timeline's player);
  **Split** (`S`) cuts the entry under the playhead; **Remove** (`Del`) removes the selected entry
  (the block stays); `Ctrl+D` duplicates it. The inspector edits names, ranges and export settings.
- **Keys** (active player): `Space` play/pause, `←`/`→` frame step, `Shift+←/→` one second,
  `Home`/`End`, `R` repeat, `M` mute, `[`/`]` speed, `0` reset view, `Ctrl+N` new player.
- **Docking**: drag a window onto the centre of a slot of its monitor's layout to dock it; a
  taken slot swaps. **Desktop mode** spans the editor over all used monitors.
- **Export**: Export > Export (`Ctrl+E`); progress and Cancel are in the status bar.
- **Zoom**: `Ctrl`+wheel or `+`/`-`; wheel scrolls; **Fit** shows the whole timeline. Zoom and
  scroll are saved.
- `F5` reloads from disk; `F7`/`F8` change the GUI scale.
- `video gui` without a directory opens the project in the current directory, or else the last
  opened one (stored in `~/.config/flat-video-editor/last_project`).

Edits are saved immediately. Trimming or splitting a timeline entry whose block is used elsewhere
creates a new block, so other uses do not change; editing a block in the inspector with
**Apply (all uses)** changes every use.

## Documentation

- [docs/project-format.md](docs/project-format.md): the INI format, for scripts and agents
- [docs/cli.md](docs/cli.md): every command, arguments and exit codes
- [docs/architecture.md](docs/architecture.md): modules and design decisions
- [docs/ffmpeg.md](docs/ffmpeg.md): subprocess safety and the export filter graph
- [docs/playback.md](docs/playback.md): the player engine and its limitations
- [docs/player.md](docs/player.md): player windows, A/B, frame info, viewport, shortcuts
- [docs/workspace.md](docs/workspace.md): windows, autosave, presets, desktop mode, docking
- [docs/workspace-format.md](docs/workspace-format.md): workspace files, for scripts and agents
- [docs/monitor-layouts.md](docs/monitor-layouts.md): monitors, layouts and slots
- [docs/testing.md](docs/testing.md): what the tests cover

## Scope

One sequential audiovisual track without gaps. Not included (yet): multiple tracks, separate
audio tracks, transitions, effects, titles, keyframes, undo (use Git: the project is plain text).

## License

Broky (vendored in `lib/broky`) is MIT-licensed source with CC BY 4.0 artwork; see its files.
