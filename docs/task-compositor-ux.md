# Task (pending): compositor editing UX

Status: **pending**, not started. For the next agent. Read `AGENTS.md` first (rules, style, Broky,
commit and push after `make test`). Update `PROGRESS.md` as you go and mark this file done at the end.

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

## Requirements

### 1. The playhead only moves when asked

- [ ] Pressing, selecting, dragging or trimming a clip (main or track) **never** moves the
      playhead. Today `DrawTrackLanes` and `DrawTimeline` call `SeekTimeline` on press: remove that.
- [ ] The playhead moves only by: clicking/dragging the **ruler**, clicking an **empty** part of a
      lane, the player's transport and keys. Document this in the README.
- [ ] Optional key: `K` (or double click on a clip) puts the playhead at the clip start; say it in
      the status bar.

### 2. Zoom that feels real

- [ ] Ctrl+wheel zooms around the mouse (keep); plain wheel scrolls in time (keep); Shift+wheel
      scrolls faster or vertically through lanes if they overflow (choose one, document it).
- [ ] Zoom range from the whole timeline down to **single frames** (and for audio, ~1 ms per few
      pixels). Check `ED.px_per_ms` limits; nothing breaks at the extremes (no float overflow,
      waveform still drawn, labels readable).
- [ ] Keys: `+`/`-` zoom around the **playhead** (not the centre) when the playhead is visible;
      `Fit` (`F` or button) shows everything; `Z` zooms to the selected clip.
- [ ] Zoom level shown in the toolbar (e.g. `1 px = 40 ms` or `25 px/frame`).

### 3. Snap, with a visible on/off

- [ ] A **Snap** toggle in the compositor toolbar (on by default), key `S`... `S` is Split today:
      use `N` for snap, or move Split to `Ctrl+B` (decide, update the README keys list).
- [ ] Holding **Alt** (or Shift) while dragging disables snap for that drag only. Write it on the
      toolbar tooltip / status bar while dragging.
- [ ] Snap targets, within ~8 px on screen (scaled with `Scale()`):
      the playhead, A/B marks, every clip start and end on **all** tracks (main included), the
      timeline start, and — at frame zoom — frame boundaries of the export fps.
- [ ] Snaps apply to: moving a clip (its start **or** its end, whichever is nearer a target),
      trimming either edge, fade handles (to clip-relative targets: the other track's edges under
      it), dragging the playhead on the ruler (optional, to clip edges).
- [ ] When snap is off, positions are exact to the mouse, rounded to whole ms (or whole frames when
      a "Frames" toggle is on — see 4).
- [ ] Settings saved in the workspace (`[workspace]` keys, documented in `docs/workspace-format.md`).

### 4. See exactly where things go

- [ ] While moving or trimming, a label next to the cursor shows the **target** start (and end, and
      length for trims) as `mm:ss.mmm` **and** frame number at the export fps, e.g.
      `01:23.480  f 2504  (len 4.200 s)`. Show the delta from where it started (`+0.320 s`).
- [ ] The ghost of the moved clip is drawn where it will land (exists for track clips; do the same
      for main entries and for drops from the library).
- [ ] When the target is refused (overlap, outside media), the ghost turns red and the label says
      why; releasing there changes nothing (today the engine refuses; make it visible before release).
- [ ] Ruler: optional **frames** display toggle (`Time | Frames`), ticks at frame boundaries when
      zoomed in enough; the playhead readout in the status bar shows both ms and frame.
- [ ] The playhead position is always readable (status bar or ruler badge) in `mm:ss.mmm` and frame.

### 5. Alignment guides across tracks

- [ ] While dragging (move, trim, fade, playhead), when the dragged edge is at the same time as an
      edge of another clip (any track), draw a **vertical guide line** through all lanes at that
      time, highlight both edges, and, if snap is on, that is a snap.
- [ ] Without dragging, hovering a clip edge shows faint guides where other clips line up exactly
      (same ms). Keep it subtle.
- [ ] Optional **grid**: with snap on and a "Grid" choice (off / 1 s / 0.5 s / 1 frame / beat at a
      BPM), draw faint grid lines and snap to them. Keep it simple: one dropdown or cycle button.

### 6. Small things that make it feel solid

- [ ] Every drag can be cancelled with `Esc` (back to where it was, nothing saved).
- [ ] Arrow keys nudge the selected clip by one frame (`Shift`: 10 frames, `Alt`: 1 ms for sound);
      each nudge is one engine call (saved), refused overlaps reported.
- [ ] Clicking a clip selects it without moving anything even if the mouse shakes by a pixel
      (keep `EDITOR_DRAG_THRESHOLD`, apply it to trims and fades too).
- [ ] The cursor shows what a press will do (move / trim / fade) — partly done.

## Constraints

- Follow `AGENTS.md`: Broky APIs only as they exist in `lib/broky/src/*.h` (do not modify Broky),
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
