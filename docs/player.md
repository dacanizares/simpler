# Players

The editor can show up to 16 players at once. Each one is an independent window that shows a
**source**: a media file, a block, or a timeline. Players share nothing except the read-only
source files: each has its own decoders, buffers, clock, audio stream, volume, speed and A/B
range (see [playback.md](playback.md#several-players)).

## Opening players

- **Window > New player** (`Ctrl+N`): a new player with the selected block, else the selected
  media, else the current timeline.
- **Dup** on a player's title bar: a copy with the same source, position, A/B, viewport and mode.
- Every media and block row in the library, and the inspector, has **Play Active** (load it into
  the **active player** and play) and **Play New** (open a new player with it and play). In a
  narrow library they read **Active** / **New**. Clicking the row itself only selects it (and
  blocks can be dragged from there). The active player is the last player window you clicked;
  its title starts with `*`. Keyboard shortcuts act on it.
- The timeline window drives one player (`[timeline] player` in its window file). Clicking the
  ruler or an entry switches that player to the timeline if it shows something else.
- Closing a player window (its `x`) stops its decoders, frees its audio stream and removes its
  file from `workspace/windows/`.

## Audio-only sources

MP3, WAV, M4A and other files without a picture import like videos (**Import media**; the library
shows "audio only"). Blocks can be cut from them and used in compositors; exports show black
while they play. A player on an audio-only source plays its sound on the audio clock (A/B repeat,
speed and volume work as usual) and shows **AUDIO ONLY** with a progress bar instead of a picture.

## Compositors with tracks

A player on a compositor with several tracks plays every track: the main track in the player
itself and each other track in a player of its own that follows it (play, pause, seeks, speed,
volume times the track volume, mute). The picture is drawn bottom track first, each track only
where it has a clip with a picture, as in the export.

## Modes

The title-bar button (**Advanced** / **Minimal**) or `Tab` switches between (saved as
`mode=compact|edit`):

- **Minimal** (new players): picture and one bar with play/pause, position bar, time, and A,
  B (with their nudges), New block. For watching and cutting blocks.
- **Advanced**: adds the info line (A/B, exact frame number, time, speed, volume, `HI-Q` or `LOW-Q`,
  `FSR ON` when on, and the loop cache: `CACHING`, `CACHED` or `NOT CACHED`), and under the picture the
  transport beside two tabs, **Playback** and **Block** (the tab shown is kept per player):

| Transport (beside the tabs) | |
|---|---|
| `\|<` `<` Play `>` `>\|` | Start (A when repeating), frame back, play/pause, frame forward, end |

| Playback tab | |
|---|---|
| Vol -, Vol + | Volume 0–200 % in steps of 10 % |
| Mute | Silence this player only. New players start muted |
| Slower, Faster | Halve/double the speed (0.25×–4×, pitch kept) |
| Copy info | Copy the exact frame description to the clipboard |
| Fit | Cycle `contain` (whole picture), `cover` (fill, edges cut), `original` (1:1 pixels) |
| Crop / Uncrop | Arm crop drawing, or remove the crop |
| Reset view | Zoom 100 %, centred, `contain` |
| Show comp | Show the current compositor (timeline) in this player |
| HQ / LQ | HQ (default): decode at the size the picture takes on screen. LQ: at most 960×540 (below) |
| FSR On / Off | Draw the picture with AMD FidelityFX FSR 1: edge-aware upscaling and sharpening (below) |

| Block tab | |
|---|---|
| A, B | Mark A at the shown frame; mark B at the end of the shown frame |
| A--, A++, B--, B++ | Shown with repeat on, or when the player shows a block. Move A or B one source frame earlier/later. With repeat on they move the marks (and show the edge frame), except on a block without marks; there, and with repeat off, they trim the block start/end, which changes every use of the block |
| Repeat | Loop A..B (A inclusive, B exclusive). An unset mark is the start/end of the source, so without marks the whole source repeats. On by default |
| Clear | Forget A and B (repeat, if on, covers the whole source again) |
| Save A..B as new block | Create blocks from A..B (below) |

## A/B and blocks

A and B are times of the player's source: media time, time inside the block, or timeline time.
Marking the same frame as A and B selects exactly that frame. **Save A..B as new block** (`B`;
**New block** in Minimal) creates:

- one block for a media or block source, a new range of the same media;
- one block per timeline entry the range crosses for a timeline source, each a range of that
  entry's media. Fragments shorter than 40 ms are skipped.

The source is never changed. New blocks are named `<block or media>_ab` (made unique).
The CLI does the same: `video block from-range TYPE ID A B`.

## Frame information

**Copy info** (`Ctrl+C`) puts an INI text on the clipboard:

```ini
[frame]
media=cam_one
file=footage/cam one.mp4
timestamp_ms=1000
pts_time=1.000000
frame_index=30
frame_index_exact=true
requested_ms=1000
fps=30/1
width=640
height=360

[source]
type=timeline
id=main
timeline_ms=3500
block=intro
entry=2
```

Frame numbers come from the media's real packet timestamps (read once with ffprobe in the
background and shared by all players), so they are exact for variable frame rate files. While the
index is being built, `frame_index=unknown` and `frame_index_exact=false`. `[source]` appears
for blocks and timelines; `entry` is 1-based. The CLI prints the same text:
`video frame TYPE ID TIME`.

## Viewport

| Action | Effect |
|---|---|
| Mouse wheel over the picture | Zoom at the cursor (10 %–3200 %) |
| Right or middle drag | Pan |
| Double click | Reset zoom and pan |
| Crop, then drag a rectangle | Show only that part of the picture (stored normalized to the source picture) |

The viewport only changes what the player shows. Media, blocks and exports never change.

## Shortcuts (active player)

| Key | |
|---|---|
| `Space` | Play/pause |
| `←` `→` | One second back/forward; with `Shift`, ten seconds |
| `↑` `↓` | Next frame / previous frame (hold to repeat) |
| `Home` `End` | Start, end |
| `I` `O` | Mark A, B |
| `R` | Repeat A..B |
| `B` | Blocks from A..B |
| `M` | Mute |
| `Tab` | Minimal / Advanced controls |
| `[` `]` | Half/double speed |
| `0` | Reset view |
| `Ctrl+C` | Copy frame info |
| `Ctrl+N` | New player |

## Audio mix

Every player has its own audio stream and its own volume and mute. When several players are
audible, each is multiplied by `1/sqrt(n)` (n = audible players) so the mix does not clip; the
Workspace panel shows the current factor.

## Performance

- At most 16 players: each has one of the 16 audio streams (`PLAYER_MAX_AUDIO`). imKairos allows
  256 windows.
- **HQ** (default) decodes the picture at the size it takes on screen (zoom and crop included,
  HiDPI pixels), never above the source, at most 2560×1440; each player on its own, with no
  shared limit (a 720p source costs about a third of a CPU core to decode). After a resize the
  player decodes again at the new size once it has changed by 15 % for half a second.
- **A/B loop cache**: with repeat on, the first pass over A..B is kept in memory (frames at the
  decoded size and the audio); later passes and seeks inside A..B play from memory, without
  ffmpeg or the disk. All players share one limit, set in Workspace panel > General (**A/B loop
  cache**: Auto, Off, 1–32 GB; saved as `loop_cache`). **Auto** is a quarter of the RAM and at
  most a third of the memory available, checked every 2 s. A loop that does not fit in what is
  left shows `NOT CACHED` and is decoded every pass. Memory per second of loop at 25 fps:
  ~92 MB at 1280×720, ~52 MB at 960×540, ~23 MB at 640×360. A/B, speed, HQ/LQ or a resize start
  a new cache.
- **LQ** decodes at most at 960×540, or 640×360 when more than 4 players are open.
- ffmpeg scales with Lanczos. HQ, LQ and FSR change only the preview: never media or exports.
- **FSR On** draws the picture with AMD FidelityFX FSR 1 (`src/fsr.h`, MIT): when the picture
  is shown larger than it was decoded (LQ, a small source, zoom, crop), EASU upscales it into a
  render texture at the size on screen before the frame is drawn, smoothing edges without
  ringing; RCAS then sharpens it while drawing (0.2 stops). In HQ at 1:1 only RCAS runs. A
  compositor with several picture tracks draws without FSR. If the shaders do not compile, the
  players draw as with FSR Off.
- A frame is uploaded to the GPU only when a new one is ready.
- Frame indexes are built once per file on one background thread and kept for the session.
