# Workspace format

```text
workspace/
  active.ini             workspace settings and monitors
  windows/<id>.ini       one file per window: players, library, inspector, timeline, panel, manager
  layouts/<id>.ini       custom layouts (see monitor-layouts.md)
  presets/<name>/        snapshots: active.ini, windows/
```

All files are INI as in [project-format.md](project-format.md): unknown keys and comments are
kept when the editor saves, every key is optional, and invalid values fall back to defaults and
are reported by `video workspace validate`. IDs follow the project's ID rules. Times are integer
milliseconds. Rectangles are normalized (0..1) to the window's monitor area.

## active.ini

```ini
[workspace]
name=Workspace
desktop_mode=false
restore_playback=false
loop_cache=auto
snap=true
grid=off
ruler=time
normal_x=100
normal_y=80
normal_width=1600
normal_height=900
preset=editing

[monitor.monitor01]
name=DP-3
layout=two_columns
enabled=true
x=0
y=0
width=2560
height=1440
```

| Key | Default | Meaning |
|---|---|---|
| `name` | Workspace | Display name |
| `desktop_mode` | false | One window over all used monitors ([workspace.md](workspace.md#desktop-mode)) |
| `restore_playback` | false | Players that were playing start again on open |
| `loop_cache` | auto | Memory for A/B loops of all players together: `auto` (a quarter of the RAM, at most a third of what is available), `off`, or a number of GB ([player.md](player.md#performance)) |
| `minimal` | false | Open the minimal audio player (albums and a music player) instead of the editor windows |
| `import_copy` | false | **Copy into project** toggle: files imported from the editor (Import media, dropped files, Audacity sessions) are copied into `media/` instead of referenced in place |
| `snap` | true | Compositor: mouse edits snap to clip edges, playhead, A/B, the start and the grid (key `N`) |
| `grid` | off | Compositor grid, drawn and snapped to: `off`, `1s`, `0.5s` or `frame` (export fps; key `G`) |
| `ruler` | time | Compositor ruler in `time` or `frames` of the export fps; in frames, unsnapped positions round to whole frames (key `T`) |
| `normal_x/y/width/height` | none | Editor window geometry in normal mode (desktop pixels) |
| `preset` | empty | Current preset: the last one loaded or saved; **Save preset** overwrites it |

`[monitor.<id>]`: `name` as the OS reports it, `layout` (default `free`), `enabled` (used in
desktop mode, default true), and the last known desktop geometry `x y width height`. Monitors
that are not connected are kept.

## windows/&lt;id&gt;.ini

Every window has the same `[window]` section (type and placement). Players add their
`[player]`, `[playback]`, `[repeat]`, `[video]`, `[viewport]` and `[crop]` sections; timelines add
`[timeline]`. New players start muted and repeating (whole source while A and B are unset); a
player file without `muted` or `[repeat] enabled` loads with `true` for them.

```ini
[window]
id=player002
type=player             ; player, library, inspector, timeline, panel, manager
monitor=monitor01
docked=true
slot=left
x=0.25                  ; used when not docked or maximized
y=0.1
width=0.45
height=0.5
maximized=false
order=0                 ; 0 = front

[player]
source_type=block       ; none, media, block, timeline
source=intro
mode=edit               ; compact or edit

[playback]
position_ms=778
playing=false
speed=1.0               ; 0.25 .. 4
volume=1.0              ; 0 .. 2
muted=false

[repeat]
enabled=true
a_ms=712                ; -1 = unset
b_ms=1083               ; exclusive

[video]
quality=hq              ; hq: decoded at the size on screen; lq: at most 960x540 (view only)
fsr=false               ; FidelityFX FSR 1 upscaling + sharpening when drawn (view only)

[viewport]
fit=contain             ; contain, cover, original
zoom=1.0
pan_x=0                 ; image point at the centre, -0.5 .. 0.5 of the image size
pan_y=0

[crop]
enabled=false
x=0                     ; normalized to the source picture
y=0
width=1
height=1
```

A timeline window:

```ini
[window]
id=timeline001
type=timeline
monitor=monitor01
docked=false
slot=
x=0
y=0.62
width=1
height=0.38
maximized=false
order=1

[timeline]
source=main
zoom_pixels_per_second=160      ; 0 = fit the whole timeline
scroll_ms=0
playhead_ms=2233
player=player001                ; player the timeline drives
```

A file without `[window] type` that has a `[player]` section is a player. The id is
`[window] id`, then `[player] id`, then the file stem.

### Older workspaces: players/

Workspaces written before windows and players were merged keep players in `players/<id>.ini`
(id in `[player] id`, no `[window] type`). They are still read. On the next save each one moves to
`windows/<id>.ini` with its comments and unknown keys, and the empty `players/` folder is
removed. Files that cannot be read as a window are never removed: they stay and are reported.

## Writing workspace files by hand or from scripts

- New player: write `windows/<id>.ini` with at least `[player] source_type` and `source`; the
  open editor picks it up within a second. Or use `video workspace add-player`.
- File names do not need to match ids: `[window] id` (or `[player] id`) wins and the file stem is
  the fallback. The editor saves each window as `<id>.ini`.
- A window whose source no longer exists is kept and reported, never deleted.
- `video workspace show|validate|set|monitor|remove|preset ...` edit the same files ([cli.md](cli.md#workspace)).
