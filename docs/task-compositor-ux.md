# Task (done): compositor editing UX

Status: **done** (2026-12-10). See "Outcome" at the end for the decisions and what was dropped.

## Goal

Editing in the compositor must feel precise and predictable, like a real editor: zoom freely,
snap when wanted (and never when not), move and trim clips without the playhead jumping, and
always see exactly where something is going (time in frames and ms), with guide lines when edges
line up across tracks. Simple and direct; grid-like and exact where it matters.

The user edits mostly sound (meditations: voice, music beds, effects on many tracks), sometimes
video. A real project to try it on: an Audacity session imported with
`tools/import_aup3.py` (11 tracks, ~50 clips), or `make test` + `tst/work/audacity project`.

## Where things are now

All in `src/gui.c` (the engine is already enough; do not change file formats unless needed):

| What | Where (search for) | Today |
|---|---|---|
| Main track (sequence) drawing, entry drag/trim | `DrawTimeline` | Press on an entry **seeks the playhead** and selects; edges trim (`EDrag_TrimStart/End`) |
| Track lanes, clip drag between tracks | `DrawTrackLanes` | Press on a clip **seeks the playhead**; drag moves in time or to another lane |
| Fade handles, edge trim of track clips | `// > CLIP EDITING` (`ClipDragView`, `ApplyClipDrag`) | Live preview, applied on release; a 4 px "no fade" zone at the edge is the only snapping |
| Zoom | `ZoomAround`, `EAction_ZoomIn/Out/Fit` | Ctrl+wheel at the mouse, `+`/`-` and toolbar buttons at the centre, saved per workspace |
| Ruler | `DrawRuler` | Seconds, adaptive steps 10 ms .. 1 h, minor ticks; no frames |
| Playhead | `SeekTimeline`, `EDrag_Playhead` | Ruler drag scrubs; any press in a lane seeks |
| Clip edits (engine) | `Timeline_MoveClip`, `Timeline_TrimClip`, `Timeline_SplitClip`, `Timeline_SetClipEnvelope`, `Timeline_TrimEntry`, `Timeline_Move` | Overlaps are refused by the engine with an error in the status bar |

## Keys (decided with the user)

WASD edits the selected clip, Q/E move the playhead. Playback keys of the active player stay as
they are (Space, arrows, Home/End, I/O, R, M, `[`/`]`, 0). Editing keys act only when the
compositor has a selected clip and **no text field has focus**; otherwise they do nothing.

| Key | Action | Today |
|---|---|---|
| `A` / `D` | Move the selected clip one frame earlier / later (export fps) | new |
| `Shift+A` / `Shift+D` | Ten frames | new |
| `Ctrl+A` / `Ctrl+D` | One millisecond (fine sound alignment) | new; **`Ctrl+D` duplicate moves to `Ctrl+J`** |
| `W` / `S` | Move the selected clip to the track above / below, same time (refused if it overlaps; main <-> tracks follows the same rules as dragging) | new; **`S` was Split** |
| `X` | Split the selected clip (or the main entry under the playhead) at the playhead | was `S` |
| `Q` / `E` | Playhead to the previous / next clip edge (any track) | new |
| `K` | Playhead to the selected clip's start | new |
| `Del` / `Backspace` | Remove the selected clip | exists |
| `Ctrl+J` | Repeat the selected clip right after itself | was `Ctrl+D` |
| `Alt+[` / `Alt+]` | Trim the selected clip's start / end to the playhead | new (`[`/`]` alone stay player speed) |
| `+` / `-` | Zoom around the playhead | exists (zooms around the centre today) |
| `Ctrl`+wheel | Zoom around the mouse | exists |
| `F` | Fit the whole timeline | new (toolbar button exists) |
| `Z` | Zoom to the selected clip | new |
| `N` | Snap on / off (shown in the toolbar) | new |
| `Alt` held while dragging | No snap for this drag (if the desktop takes Alt+drag, e.g. KDE, use `Shift` and say so) | new |
| `G` | Grid: off -> 1 s -> 0.5 s -> 1 frame | new |
| `T` | Ruler in time / frames | new |
| `Esc` | Cancel the drag in progress (nothing saved) | new |

Each key edit is one engine call (saved immediately); a refused move (overlap, outside the media,
before 0) changes nothing and says why in the status bar. Update the README keys list and the
toolbar button labels/tooltips (`Split clip (X)`, `Dup. clip (Ctrl+J)`).

## Requirements

### 1. The playhead only moves when asked

- [x] Pressing, selecting, dragging or trimming a clip (main or track) **never** moves the
      playhead. Today `DrawTrackLanes` and `DrawTimeline` call `SeekTimeline` on press: remove that.
- [x] With the mouse, the playhead moves **only** by clicking or dragging the **ruler** (the strip
      with the times). A click anywhere in the lanes — on a clip or on an empty part — never moves
      it; an empty part only clears the selection. Today `DrawTrackLanes` (empty lane) and
      `DrawTimeline` (empty part of the main track) seek on click: remove that too.
- [x] The ruler is easy to hit and clearly the place for it: taller than today's 18 px (about
      26 px scaled), its own background, highlighted under the mouse, and the playhead's red
      triangle sits in it. (The user marked exactly this strip — the one with `6:00`, `6:05` —
      as the only place where the mouse moves the red playhead line.)
- [x] Besides the ruler, only explicit commands move it: playback, the player's keys, `Q`/`E`/`K`
      and their double-click equivalent. Document this in the README.
- [x] `K` (and double click on a clip) puts the playhead at the clip start; `Q`/`E` jump to the
      previous/next clip edge (see Keys).

### 2. Zoom that feels real

- [x] Ctrl+wheel zooms around the mouse (keep); plain wheel scrolls in time (keep); Shift+wheel
      scrolls faster or vertically through lanes if they overflow (choose one, document it).
- [x] Zoom range from the whole timeline down to **single frames** (and for audio, ~1 ms per few
      pixels). Check `ED.px_per_ms` limits; nothing breaks at the extremes (no float overflow,
      waveform still drawn, labels readable).
- [x] Keys: `+`/`-` zoom around the **playhead** (not the centre) when the playhead is visible;
      `Fit` (`F` or button) shows everything; `Z` zooms to the selected clip.
- [x] Zoom level shown in the toolbar (e.g. `1 px = 40 ms` or `25 px/frame`).

### 3. Snap, with a visible on/off

- [x] A **Snap** toggle in the compositor toolbar (on by default), key `N` (see Keys).
- [x] Holding **Alt** while dragging disables snap for that drag only. Write it on the toolbar
      tooltip / status bar while dragging.
- [x] Snap targets, within ~8 px on screen (scaled with `Scale()`):
      the playhead, A/B marks, every clip start and end on **all** tracks (main included), the
      timeline start, and — at frame zoom — frame boundaries of the export fps.
- [x] Snaps apply to: moving a clip (its start **or** its end, whichever is nearer a target),
      trimming either edge, fade handles (to clip-relative targets: the other track's edges under
      it), dragging the playhead on the ruler (optional, to clip edges).
- [x] When snap is off, positions are exact to the mouse, rounded to whole ms (or whole frames when
      a "Frames" toggle is on — see 4).
- [x] Settings saved in the workspace (`[workspace]` keys, documented in `docs/workspace-format.md`).

### 4. See exactly where things go

- [x] While moving or trimming, a label next to the cursor shows the **target** start (and end, and
      length for trims) as `mm:ss.mmm` **and** frame number at the export fps, e.g.
      `01:23.480  f 2504  (len 4.200 s)`. Show the delta from where it started (`+0.320 s`).
- [x] The ghost of the moved clip is drawn where it will land (exists for track clips; do the same
      for main entries and for drops from the library).
- [x] When the target is refused (overlap, outside media), the ghost turns red and the label says
      why; releasing there changes nothing (today the engine refuses; make it visible before release).
- [x] Ruler: optional **frames** display toggle (`Time | Frames`), ticks at frame boundaries when
      zoomed in enough; the playhead readout in the status bar shows both ms and frame.
- [x] The playhead position is always readable (status bar or ruler badge) in `mm:ss.mmm` and frame.

### 5. Alignment guides across tracks

- [x] While dragging (move, trim, fade, playhead), when the dragged edge is at the same time as an
      edge of another clip (any track), draw a **vertical guide line** through all lanes at that
      time, highlight both edges, and, if snap is on, that is a snap.
- [x] Without dragging, hovering a clip edge shows faint guides where other clips line up exactly
      (same ms). Keep it subtle.
- [x] Optional **grid**: with snap on and a "Grid" choice (off / 1 s / 0.5 s / 1 frame / beat at a
      BPM), draw faint grid lines and snap to them. Keep it simple: one dropdown or cycle button.

### 6. Small things that make it feel solid

- [x] Every drag can be cancelled with `Esc` (back to where it was, nothing saved).
- [x] WASD edits the selected clip as in the Keys table (A/D nudge, W/S change track); each
      press is one engine call (saved), refused moves reported. Arrows stay player keys.
- [x] Clicking a clip selects it without moving anything even if the mouse shakes by a pixel
      (keep `EDITOR_DRAG_THRESHOLD`, apply it to trims and fades too).
- [x] The cursor shows what a press will do (move / trim / fade) — partly done.

## Constraints

- Follow `AGENTS.md`: imKairos APIs only as they exist in `3rd/imKairos/src/*.h` (do not modify imKairos),
  engine without raylib, files are the source of truth (every finished edit saved at release, not
  during the drag), no new file formats for clip data.
- Keep the code readable step by step; put snapping in its own section (`// > SNAP`), ideally as
  pure functions (target list + candidate time + threshold in ms -> snapped time and the matched
  target) so they can be unit tested without a display. If they end up engine-side (no raylib),
  test them in `tst/test_engine.c`.
- No regressions in `make test` and `make test-gui`. Extend `make test-gui` (the autotest in
  `main` of `gui.c`) for what can be scripted: e.g. select a clip and check the playhead did not
  move; a snapped move lands exactly on another clip's end; Esc cancels a drag.
- Performance: the compositor of an imported session (11 lanes, 50+ clips, waveforms) must stay
  smooth; compute guide/snap targets once per drag (or per frame in O(clips)), not per pixel.

## Done when

- All boxes above are checked or explicitly dropped with a reason in this file.
- README (compositor section and keys) and `docs/workspace-format.md` are updated.
- `make test` and `make test-gui` pass; screenshots (`VIDEO_GUI_SHOT=...`, see
  `docs/testing.md`) of a drag with guides and the position label are checked by eye.
- `PROGRESS.md` has a section for this work, and this file says **done**.

## Outcome

- Snapping is engine-side and pure (`src/snap.c`: targets, `Snap_Find`, grid/frame arithmetic
  for fractional fps), unit tested in `tst/test_engine.c`. The GUI's `// > SNAP` section builds the
  targets every frame (O(clips)) and applies them. `Timeline_ClipFitsAt` lets the ghost turn red
  before the release; `Timeline_MoveClipToTrack` moves a clip to another track in one save (also
  `video timeline clip ID move TRACK N START TO_TRACK`).
- Decisions: `Shift`+wheel scrolls five times faster (lanes do not scroll vertically). `Shift`
  also disables snap during a drag, like `Alt` (for desktops that take Alt+drag). `W`/`S` skip
  the main track (a sequence takes no free clips, as when dragging). `A`/`D`/`W`/`S` on a main
  track entry are refused with the reason: entries follow each other, they are reordered by
  dragging. Fade handles snap to every target (other tracks' edges included). Zoom range 1 px =
  50 s .. 10 px per ms. A/D step to frame lines (from between two lines, the first press goes to
  the neighbour line), so clips stay frame-exact.
- Dropped: the "beat at a BPM" grid (kept simple: off / 1 s / 0.5 s / frame). Cursor shapes:
  imKairos has only default, text and resize cursors, so trims and fades show resize and a move
  keeps the default one; the label and ghost show what the drag does.
- Tests: `make test-gui` checks the playhead, Esc, exact and snapped moves (with the guide),
  A/Ctrl+D, W/S and Q/E on the imported Audacity session through the same functions the mouse
  and keys call (raylib cannot inject mouse presses). Screenshots with `VIDEO_GUI_SHOT_DRAG`
  (docs/testing.md) of a snapped move (gold ghost, guide, label) and a refused one (red ghost,
  reason) were checked by eye.
- Also fixed: after a background Audacity import the editor reloads the project; before, a
  reload during the import could leave the new compositor without its tracks.
