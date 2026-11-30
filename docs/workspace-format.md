# Workspace format

```text
workspace/
  active.ini             workspace settings and monitors
  players/<id>.ini       one file per player window
  windows/<id>.ini       one file per other window (library, inspector, timeline, panel)
  layouts/<id>.ini       custom layouts (see monitor-layouts.md)
  presets/<name>/        snapshots: active.ini, players/, windows/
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
normal_x=100
normal_y=80
normal_width=1600
normal_height=900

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
| `normal_x/y/width/height` | none | Editor window geometry in normal mode (desktop pixels) |

`[monitor.<id>]`: `name` as the OS reports it, `layout` (default `free`), `enabled` (used in
desktop mode, default true), and the last known desktop geometry `x y width height`. Monitors
that are not connected are kept.

## players/&lt;id&gt;.ini

```ini
[player]
id=player002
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

[window]
monitor=monitor01
docked=true
slot=left
x=0.25                  ; used when not docked or maximized
y=0.1
width=0.45
height=0.5
maximized=false
order=0                 ; 0 = front
```

## windows/&lt;id&gt;.ini

```ini
[window]
id=timeline001
type=timeline           ; library, inspector, timeline, panel
monitor=monitor01
docked=false
slot=
x=0
y=0.62
width=1
height=0.38
maximized=false
order=1

[timeline]              ; timeline windows only
source=main
zoom_pixels_per_second=160      ; 0 = fit the whole timeline
scroll_ms=0
playhead_ms=2233
player=player001                ; player the timeline drives
```

## Writing workspace files by hand or from scripts

- New player: write `players/<id>.ini` with at least `[player] source_type` and `source`; the
  open editor picks it up within a second. Or use `video workspace add-player`.
- File names do not need to match ids: `[player] id` / `[window] id` win and the file stem is
  the fallback. The editor saves each window as `<id>.ini`.
- A window whose source no longer exists is kept and reported, never deleted.
- `video workspace show|validate|set|monitor|remove|preset ...` edit the same files ([cli.md](cli.md#workspace)).
