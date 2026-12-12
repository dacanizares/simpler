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
[imKairos](https://github.com/equilaterus/imKairos) (Broky's GUI) for the GUI. FFmpeg and FFprobe are
used as subprocesses.

## Build

Requirements: a C compiler, `make`, raylib 5.5 (found via `pkg-config`, see
[lib/raylib](lib/raylib/README.md) for other options), and `ffmpeg` + `ffprobe` in `PATH`.

The GUI library is the `3rd/imKairos` submodule; fetch it and its art (not its own raylib copy):

```sh
git submodule update --init 3rd/imKairos
git -C 3rd/imKairos submodule update --init art/broky
```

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
| File  1 Media  2 Blocks  3 Compositor  Export  Window  project  |
+-----------+-------------------------------+--------------------+
| 1 Media   | * player001 - compositor main | Inspector          |
| 2 Blocks  |   picture, A/B, New block     | 1 Media / 2 Block /|
|           |   transport, volume, speed    | 3 Compositor       |
+-----------+-------------------------------+--------------------+
| 3 Compositor: Split  Remove  Dup.  Zoom  Fit  Snap  Grid  Ruler |
| ruler (moves the playhead) / lanes with clips / guides          |
+----------------------------------------------------------------+
| status                                              position    |
+----------------------------------------------------------------+
```

The GUI follows three steps, numbered the same in the menus, windows and inspector:

1. **Media**: import the videos (**Import video**, `Ctrl+I`, or drop files on the window). Tag
   them in the inspector: type a name and press **New tag**, then click the tags that apply
   (green = applied). The media list shows each video's tags.
2. **Blocks**: open a video in a player, mark **A** (`I`) and **B** (`O`), press **New block**
   (`B`). A block is a named piece A..B of a video.
3. **Compositor**: drag blocks into it (or **Add to compositor**), arrange and trim the clips,
   then **Export**. On disk a compositor is a timeline (`timelines/`, `video timeline ...`).

Opening a project asks for its **passkey** (`123` until you change it with File > Change
passkey, or `video project passkey OLD NEW`). With a wrong passkey the project stays closed.
It keeps the project from being opened by accident in the editor; it does not encrypt anything.

Every panel is a window: move it by its title bar, resize it from its bottom edge, **Max** fills
the monitor. **Window** opens more players and toggles panels and the Workspace panel
(monitors, layouts, desktop mode, presets). The arrangement is saved in `workspace/` and restored
next time ([docs/workspace.md](docs/workspace.md)).

- **Import**: 1 Media > Import media (video or audio such as MP3), or drop files on the window;
  **Import folder** adds every media file under the project folder. Drop a folder to open it as a
  project. The 1 Media menu lists every media; the inspector can **Replace file** (a better encode;
  blocks keep their times), **Rename id**, **Move / rename file** and **Reimport**; **Find missing**
  relinks files moved inside the project.
- **Same library on several computers**: every **Move / rename file** is logged in `moves.ini`.
  When the project opens on another computer with the library still in its old place, the moves
  it has not run yet are replayed (renames only, nothing is copied). Conflicts and missing files
  open a dialog and the file manager (1 Media > Library moves; `video media moves`).
- **Albums**: in the media or block inspector, **New album** and one toggle per album add or take
  out the selected media or block; the media list has **All media** and one button per album
  (album order, blocks shown as "block of ..."). Blocks take tags like media (block inspector).
- **Minimal audio player**: the **Music** tab in the menu bar (or Window > Minimal audio player)
  hides the editor windows (the **Editor** tab brings them back) and shows
  albums (Up/Down order them, New album), the chosen album's items (click plays, Up/Down/Out) or
  every audio file (**+ album** adds to the last album chosen), and a transport (previous, play,
  next, Repeat/Once, volume, seek bar). It plays the list in order. `Space`, `←`/`→`, `↑`/`↓`.
  **Editor** goes back. Saved as `minimal` in `workspace/active.ini`.
- **Windows** menu: every window front to back, a click brings it to the front; **Reorder and edit
  windows...** opens the Windows manager (Front/Up/Down/Back and each window's properties).
- **Players**: up to 16, each with its own source, volume, mute, speed and A/B repeat. New players
  start muted and repeating (the whole source until A/B are marked). Every video and block has **Play Active** (load into the active player, title marked `*`, and play) and
  **Play New** (open a new player and play), in its list row and in the inspector. Clicking a row
  only selects it. Players
  switch between **Minimal** and **Advanced** controls on their title bar (or `Tab`); **Dup** copies one
  ([docs/player.md](docs/player.md)).
- **New block**: in a player mark **A** (`I`) and **B** (`O`), press **New block** (`B`); the
  buttons are on the Minimal bar and in the **Block** tab of Advanced mode. The **Playback** tab
  (Advanced) has volume, mute, speed, view, **HQ/LQ** and **FSR On/Off**. For a compositor player
  it makes one block per clip the range crosses; the source does not change.
- **Fine-tune by one frame**: with repeat on, or when the player shows a block, small
  **A--** **A++** **B--** **B++** buttons appear next to A and B. With repeat they move the marks;
  on a block without repeat or without marks they trim the block's start/end (every use of the
  block changes).
- **Exact frames**: the player shows the real frame number; **Copy info** (`Ctrl+C`) copies the
  frame's media, timestamp and index as text.
- **View**: wheel zooms at the cursor, right/middle drag pans, double click resets, **Crop** shows
  part of the picture. Only the view changes.
- **Assemble**: drag a block from the Blocks list into the compositor, or select it and press
  **Add to compositor**. Each use of a block is a clip. Drag clips to reorder; drag a clip's
  left/right edge to trim it.
- **Playhead**: with the mouse it moves **only** on the ruler (the strip with the times: click or
  drag, it snaps to clip edges). Clicking, dragging or trimming a clip never moves it; clicking an
  empty part of a lane only clears the selection. Besides the ruler: playback, the player's keys,
  `Q`/`E`/`K` and a double click on the selected clip (its start). It drives the compositor's player.
- **Edit clips**: **Split clip** (`X`) cuts the selected track clip (or the main clip under the
  playhead) at the playhead; **Remove clip** (`Del`) takes it out of the compositor (the block
  stays); **Dup. clip** (`Ctrl+J`) duplicates it. The inspector edits names, ranges and export settings.
- **Precise editing**: while moving or trimming, a label next to the cursor shows where the clip
  goes (`00:07.000 f 210 .. 00:09.000 f 270  len 2.000 s  (+3.000 s)`, frames at the export fps)
  and a ghost shows where it lands; red ghost and the reason when it cannot go there (overlap,
  main track), and releasing there changes nothing. `Esc` cancels any drag. **Snap** (toolbar or
  `N`, on by default): within 8 px, edges go to clip edges of every track, the playhead, A/B, the
  start, the grid and (zoomed in) frame lines; hold `Alt` (or `Shift`) for no snap in one drag. A
  cyan **guide** crosses all lanes where the dragged edge lines up with another clip (faint when
  hovering an edge that lines up). **Grid** (`G`): off, 1 s, 0.5 s, 1 frame. **Ruler** (`T`): time
  or frames; in frames, positions without snap round to whole frames. The status bar shows the
  playhead as `mm:ss.mmm f N`.
- **Keys** (active player): `Space` play/pause, `←`/`→` one second back/forward (`Shift`: ten
  seconds), `↑`/`↓` next/previous frame, `Home`/`End`, `R` repeat, `M` mute, `[`/`]` speed,
  `0` reset view, `Ctrl+N` new player.
- **Compositor keys** (not while typing in a field; the clip keys do nothing without a selected
  clip). Each edit is saved at once; a refused one changes nothing and says why in the status bar.

  | Key | Action |
  |---|---|
  | `A` / `D` | Selected clip one frame earlier / later (export fps); `Shift`: ten frames; `Ctrl`: one ms |
  | `W` / `S` | Selected clip to the track above / below, same time (the main track is skipped) |
  | `X` | Split at the playhead |
  | `Del` / `Backspace` | Remove the selected clip |
  | `Ctrl+J` | Repeat the selected clip right after itself |
  | `Alt+[` / `Alt+]` | Trim the selected clip's start / end to the playhead |
  | `Q` / `E` | Playhead to the previous / next clip edge (any track) |
  | `K` | Playhead to the selected clip's start (or double click it) |
  | `+` / `-` | Zoom around the playhead (the centre when it is out of view) |
  | `F` / `Z` | Fit the whole compositor / zoom to the selected clip |
  | `N` / `G` / `T` | Snap on/off, grid, ruler in time or frames |
  | `Esc` | Cancel the drag in progress |

  `A`/`D`/`W`/`S` act on clips of the tracks other than main; main track clips follow each other
  (drag them to reorder).
- **Docking**: drag a window onto the centre of a slot of its monitor's layout to dock it; a
  taken slot swaps. **Desktop mode** spans the editor over all used monitors.
- **Tracks**: **+ Track** adds a track on top. Each track is a lane; the top one covers the ones
  below where it has a picture, and every unmuted track is heard. Drop a block on a lane to place
  it at that time, drag clips in time or to another lane, `Del` removes the selected clip. The
  compositor inspector lists the tracks (scroll the inspector to reach them): name and volume
  (dB and %), the **volume in dB** to type (-60 = silence .. +6; `Enter` or a click elsewhere
  saves it), **-1 / +1** dB, **Mute**, **Up/Down** (priority), **Place** (selected block at the
  playhead), **Del** (empty track). A clip's gain adds to its track's volume (in dB). The compositor's player plays all tracks.
- **Sound editing** (Audacity-like, nothing is rendered): track clips show their waveform as it
  will be heard. Drag the white squares on a clip's top edge to set its **fade in / fade out**,
  drag its left/right edge to **trim** it (the sound stays in place), **Split clip** cuts the
  selected track clip at the playhead (the fades go to the outer parts), **Dup. clip** repeats it
  right after itself. Clicking a track clip opens its fields in the compositor inspector: fade in,
  fade out, gain in dB (-60 = silence .. +12; `-1 dB` / `+1 dB`, **No fades**). An export to `.mp3 .m4a .opus .ogg .flac .wav`
  writes only the sound. Audacity sessions: Import media with the `.aup3` (or drop it on the window), or
  `python3 tools/import_aup3.py SESSION.aup3 PROJECT [--copy]` ([docs/import-audacity.md](docs/import-audacity.md)).
- **Copy into project** (toggle under the Media buttons, saved in the workspace): ON copies
  imported files (Import media, dropped files, Audacity sessions) into the project's `media/`;
  OFF references them where they are.
- **Export**: Export > Export (`Ctrl+E`); progress and Cancel are in the status bar.
- **Zoom**: `Ctrl`+wheel around the mouse, `+`/`-` around the playhead, from the whole compositor
  down to 10 px per ms (a frame is hundreds of pixels); the toolbar shows the level (`1 px = 40 ms`
  or `25 px/frame`). Wheel scrolls in time, `Shift`+wheel five times faster. **Fit** (`F`) shows
  everything, `Z` the selected clip. Zoom, scroll, snap, grid and ruler are saved in the workspace.
- `F5` reloads from disk; `F7`/`F8` change the GUI scale.
- `video gui` without a directory opens the project in the current directory, or else the last
  opened one (stored in `~/.config/flat-video-editor/last_project`).

Edits are saved immediately. Closing the editor (window button or File > Quit) asks first when
the project changed in this session or an export or Audacity import is still running; otherwise it
closes at once. Trimming or splitting a clip whose block is used elsewhere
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

A main sequence plus layered tracks with freely placed clips (video, or audio only such as MP3
music). Not included (yet): transitions, effects, titles, keyframes, picture-in-picture sizing,
undo (use Git: the project is plain text).

## License

Broky's GUI (the `3rd/imKairos` submodule) is MIT-licensed source with CC BY 4.0 artwork; see its files.
