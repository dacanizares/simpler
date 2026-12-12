# Progress: Multi-Player Video Workspace upgrade

Working notes so the work can resume at any point. Update this file in the same commit as each
step. Branch: `flat-video-editor`. Rule: `make test` passes before every commit, then push.

Legend: `[x]` done and pushed, `[~]` in progress, `[ ]` pending.

## Done

- [x] Independent players: per-player audio stream, volume, mute, speed, A/B repeat (f8d9d75)
- [x] Kill ffmpeg children when the editor dies, orphan test (92b312d)
- [x] Workspace engine: sources, exact frame info, viewport, monitors, layouts, presets,
      CLI `frame`, `block from-range`, `workspace ...` (ab72c5e)
- [x] AGENTS.md: commit and push rule (1e07ef3)

## Export safety (user request: "no quiero que fallen cosas")

Measured: the single concat export decodes every timeline entry at once, about 30 MB per entry
at 1080p (24 entries 2.0–2.5 GB, 72 entries 3.4 GB).

- [x] Memory watchdog: poll the ffmpeg RSS from `/proc/<pid>/statm` while exporting; stop with a
      clear error above `memory_limit_mb` (default: half of the physical RAM). Test with a tiny limit.
- [x] Chunked export: more than `max_inputs` entries (default 16) are rendered in parts of that
      many entries (video in the final codec, PCM audio, NUT container, beside the output as
      `<output>.part-NNN.nut`), then joined with the concat demuxer (`-c:v copy`, audio encoded
      once). Parts are always deleted. Test: chunked and single exports have the same frame
      count, duration, colours and audio sync.
- [x] Docs: ffmpeg.md, project-format.md (`[export] max_inputs`, `memory_limit_mb`), architecture.md
      (intermediate parts exception).
- Results: parts match a single run (frames, durations, colours, sync; no timestamp gaps; audio
  differs only by AAC coding noise). 240 entries at 1080p: 16 runs, peak 1.9 GB, 65 s.

## GUI phases (spec sections)

- [x] G1 Player windows in gui.c: N Broky player windows using the new Player API; close releases
      the player; Compact/Edit mode; volume, mute, speed; frame step; copy frame info
      (SetClipboardText + Frame_FormatInfo); A/B set/clear/repeat; create blocks from A/B;
      duplicate player; per-player mix headroom.
- [x] G2 Viewport UI: zoom at cursor, pan drag, fit modes, crop edit, reset.
- [x] G3 Timeline: zoom and scroll persisted in the workspace, adaptive ruler steps (10 ms .. 1 h, minor ticks).
- [x] G4 Workspace persistence in the GUI: load on start, debounced autosave, external change
      detection (Workspace_Signature), presets save/load UI (Window menu, Workspace panel),
      restore playback toggle in the Workspace panel.
- [x] G5 Desktop mode: one window spanning the enabled monitors, normal mode restore, monitor
      change recovery (MatchMonitors, keep windows of disconnected monitors). Not verified on
      several real monitors here (one display); KDE may clamp the span to the work area.
- [x] G6 Docking: per-monitor layouts, dock by dragging onto a slot centre (Shift = no dock),
      swap with the occupant, Max title button, Workspace panel (desktop mode, monitors: used,
      layout cycle, Dock windows; presets). make test-gui docks into grid_2x2.
- [x] G7 Performance safeguards: max 10 players, 640x360 decode above 4 players, upload only new
      frames, one shared background frame-index cache. (Pausing hidden players: not done.)

GUI notes: every panel is a Broky window (`Editor_Win` runtime + `Ws_Window` saved state, looked
up by id). `make test-gui` drives a scripted session (second player, A/B repeat) and checks the
saved workspace files. Shortcuts act on the active player (title marked `*`): Space, ←/→ one second (Shift: ten), ↑/↓ one frame,
I/O = A/B, R repeat, M mute, [ ] speed, Ctrl+C copy frame info, 0 reset view, Ctrl+N new player.

## Docs and acceptance

- [x] docs/player.md, workspace.md, workspace-format.md, monitor-layouts.md
- [x] Update playback.md, testing.md, cli.md, architecture.md, AGENTS.md layout list, README
- [x] Known limits documented in workspace.md (KDE work-area clamp, multi-monitor not verified
      on real hardware).
- [x] 26-step acceptance scenario automated (`make test-acceptance`): 28/28 checks pass on two
      real 1920x1080 monitors (KDE Wayland/XWayland granted 3840x1036 for the span: the work
      area height, as documented). Two runs in a row, both green.

## Workflow naming

- [x] GUI follows three numbered steps: 1 Media (import videos), 2 Blocks (A..B in a player,
      **New block**), 3 Compositor (the timeline window; its uses of blocks are "clips"). Menus
      File / 1 Media / 2 Blocks / 3 Compositor / Export / Window; the Edit menu is gone. A, B and
      New block are on the Compact player bar; the compositor toolbar has clip tools only. Empty
      lists show what to do next. Files and CLI keep "timeline".

## Tags and passkey

- [x] Tags: project list in `project.ini [tags]` (id=name), `tags=` in media INIs; engine
      `tag.c`; CLI `tag list|create|rename|delete`, `media tag|untag`, `media list --tag`; GUI
      toggles + New tag in the Media inspector, tags in the media list, 1 Media > Delete tag.
- [x] Passkey: GUI asks before loading a project (default 123; salted SHA-256 in project.ini);
      File > Change passkey, `project passkey OLD NEW`. `VIDEO_PASSKEY` for the GUI tests.
      The CLI does not ask for it.

## One-frame nudges

- [x] A--/A++/B--/B++ beside A and B (Edit and Compact), only with A/B repeat or a block source:
      move the repeat marks, or trim the block start/end. `make test-gui` checks both.

## Play buttons

- [x] Play Active / Play New on every media and block row and in the inspector (replacing the
      Preview buttons); a row click only selects. `make test-gui` checks both.

## Custom cursor

- [x] The system cursor is hidden and Broky draws its own each frame (`GUI_DrawCursor`, as in
      Broky's smoke example); the compositor's trim edges use Broky's resize cursor.

## Monitors of different sizes (Steam Deck 1280x800 + 1920x1080)

- [x] Normal window restored onto a connected monitor (moved and shrunk to fit); first window
      90% of a monitor smaller than 1600x900; window left off screen after a monitor change is
      moved back; desktop mode puts the bars on the monitor the editor is on now (was: the one
      it started on). Window moved before it is resized (KWin fits a resize to the current
      monitor). XWayland forced (native Wayland: no window positioning, unrotated monitor
      sizes). Autotest screenshot cropped to the framebuffer (raylib 5.5 reads size x DPI).
      Verified on the real Deck + 1920x1080 desk: `make test-gui`, `tst/run_acceptance.sh`
      (28/28, desktop span 3520x1018), normal window restored on each monitor and when gone.
- [x] Desktop mode fullscreen over the used monitors on X11 (`src/x11win.c`): covers the KDE
      panel and stays above it; the launcher still opens on top. Span now 3520x1080.

## Workspace files

- [x] Players and windows in one folder: `workspace/windows/<id>.ini` with `[window] type=player`
      (was `players/<id>.ini`). Old `players/` files are still read and moved on the next save,
      comments kept; files that do not read as a window are never removed.
- [x] Presets: any name (made into a valid id), empty = next free `presetNN` (prefilled in the
      prompt; `video workspace preset save` without a name too); saving an existing name
      updates it; the Window menu lists the first 8 to load, the Workspace panel all that fit.
- [x] Current preset (`[workspace] preset`): Save preset overwrites it, Save preset as... asks;
      Rename and Delete (second click confirms) in the Workspace panel;
      `video workspace preset rename|delete`. Old-format presets (players/) load and delete.

## Window list and manager

- [x] **Windows** menu: every window front to back, click brings it to the front.
- [x] **Windows** manager window (type `manager`): Front / Up / Down / Back, and the selected
      window's placement and player properties, edited in place. Autotest checks the reordering.

## Audio-only media

- [x] MP3 (any file without video): import, blocks, export (black picture), player plays the sound
      and shows AUDIO ONLY with progress. Tests: `test_player` audio-only section, functional export.

## Library maintenance

- [x] `media scan` / **Import folder**: every media file under the project folder (recursive).
- [x] `media rename` (blocks, players and presets follow), `media move` (file on disk, rename(2)
      only), `media replace` (better file, blocks must fit), `media find-missing`,
      `block replace` (every compositor use). GUI: 1 Media menu lists all media; inspector buttons.

## Layered tracks (multitrack)

- [x] Format: `[timeline] tracks=` priority order, `[track.<id>]` with `NNNN=BLOCK@START_MS`
      clips placed freely, volume, mute. `main` = `[sequence]`. Old timelines unchanged.
- [x] Engine + CLI: `timeline track add|remove|move|set`, `timeline clip add|move|remove`,
      overlaps refused, block delete/replace/references include clips, validation.
- [x] Export: one ffmpeg run, tracks overlaid bottom to top (gaps and audio-only transparent),
      unmuted tracks mixed at their volume. Functional tests check colours and audio.
- [x] GUI: one lane per track (priority order), **+ Track**, track list in the compositor
      inspector (Up/Down, Mute, Vol, Place, Del), blocks dropped on a lane at that time, clips
      dragged in time or to another track, Delete removes. Preview: one synced player per track,
      drawn bottom to top where each track has a picture (checked on screen).

## Albums and minimal audio player

- [x] `albums/<id>.ini`: ordered media lists with an album order; `video album ...`; media
      rename/remove respect albums; validate reports unknown items.
- [x] GUI: album toggles + New album in the media inspector, album filter in the media list.
- [x] Minimal audio player (`[workspace] minimal`): albums, list, transport, auto-advance, repeat.
- [x] Blocks like media in the library: block tags (`tags=`, `video block tag|untag`, kept by
      split/trim forks), albums hold `block:<id>` items (library list, minimal player, inspector).
- [x] New players start muted and repeating (whole source until A/B are marked; Clear keeps
      repeat). `add-player --sound --no-repeat`. A frame step right after a seek no longer repeats
      the shown frame (steps wait for the seek's frames).
- [x] Broky updated (tabs, draw state). Players use the dark theme (Abstractica); Broky tabs in
      the Inspector and the Workspace panel, and Editor | Music tabs in the menu bar.
- [x] Players: HQ (decode at the size on screen, shared pixel budget) / LQ (960x540), Lanczos,
      FSR 1 (EASU + RCAS shaders) On/Off, saved as `[video] quality` and `fsr`; edit mode has
      the transport beside Play and Block tabs.
- [x] Player modes renamed Minimal / Advanced (title-bar button, inspector); `Tab` switches the
      active player (the workspace keeps `mode=compact|edit`). Minimal is the one-bar player (no
      tabs); Advanced has the Playback and Block tabs.

- [x] Library moves: every `media move` is logged in `moves.ini`; another computer replays the
      pending moves when the project opens (`media moves apply`), with conflicts and missing
      files in a dialog (file manager opened on the first conflict) and `cache/moves-report.txt`.
      `media move` also fixed: a folder given with a trailing `/`, and media sharing one file.

- [x] Broky 9728d83 allows 256 open windows (was 16): up to 16 players (one audio stream each).

- [x] HQ: no shared pixel budget; every HQ player decodes at its own size on screen (max 1440p).

- [x] A/B loop cache: the first pass over A..B stays in memory (frames and audio); later passes
      and seeks inside it run without ffmpeg. Shared limit `loop_cache` = auto (RAM/4, at most a
      third of the available memory), off or GB, in Workspace panel > General; info line shows
      CACHING / CACHED / NOT CACHED.

## Light audio editing (Audacity-like, nothing rendered)

Goal: cut, fade in/out and gain on the compositor's tracks as text, and import the Audacity
sessions (`.aup3`, float32 copies of every edit: 540 MB for a 12 min session) as a few INI lines.

- [x] Clip envelope: `NNNN=BLOCK@START fade_in=MS fade_out=MS gain=X` in `[track.<id>]`;
      `timeline clip set|trim|split`; per-sample `aeval` in export and in the player's decoder
      (works from any seek offset, before the tempo change). Tests: engine filter text, player
      fade/silence, functional export levels, split/trim/fork, unknown option kept.
- [x] Sound-only export by extension (`.mp3 .m4a .opus .ogg .flac .wav`): `-vn` inputs, tracks
      mixed, one run; default `export/ID.mp3` for timelines without pictures. 4 s: 62 MB vs 1.2 GB.
- [x] GUI: waveform in track clips (engine `peaks.c`: 1 byte per 10 ms in cache/peaks/, built by a
      background worker, redone when the media file changes), drawn with the envelope applied on a
      48 dB scale; fade handles on the top edge, edge trim (sound stays in place, clamped to the
      neighbours and the media), Split clip / Dup. clip on the selected track clip, clip
      inspector (fade in/out, gain, -1/+1 dB, No fades). `VIDEO_GUI_SHOT=shot.png` screenshot aid.
      Checked on the imported Sesion3-Remake (11 lanes). Drags are interactive: not automated.
- [x] `.aup3` importer (`tools/import_aup3.py`, docs/import-audacity.md): tracks, clips, gains,
      mute; clips matched to the audio files sample by sample, baked fades/gain measured back
      into `fade_in`/`fade_out`/`gain`, pasted copies via shared blocks; only unexplained sound
      extracted to FLAC. Sesion3-Remake.aup3: 540.7 MB -> 18 MB, export matches Audacity's
      within 1 dB in 1454/1460 half-seconds (the rest: a curved fade made linear).
- [x] Mono sources play at full level on both sides (was -3 dB: ffmpeg's upmix), export + player.
- [x] Copy into project: `import_aup3.py --copy`; Media panel toggle (`[workspace] import_copy`)
      for Import media, dropped files and `.aup3` imports (run in the background from the GUI,
      then the new compositor opens). `make test-gui` checks both imports copy into media/.
- [ ] Optional: still images as clips, `.osp` importer.

## Pending tasks for the next agent

- [x] Compositor editing UX ([docs/task-compositor-ux.md](docs/task-compositor-ux.md), done):
      the playhead moves only from the ruler (taller, highlighted) and explicit commands; snap
      (`N`, Alt/Shift = none) to clip edges of all tracks, playhead, A/B, grid (`G`) and frames;
      cyan alignment guides; position label in `mm:ss.mmm f N` with length and delta; ghosts
      (red with the reason when refused, nothing saved on release); `Esc` cancels; WASD/Q/E/K/X/
      Alt+[ ]/F/Z keys; zoom down to 10 px/ms with the level in the toolbar; ruler in frames
      (`T`). Engine: `snap.c`, `Timeline_ClipFitsAt`, `Timeline_MoveClipToTrack`. Settings in
      `[workspace] snap grid ruler`.

- [x] Close confirmation: the window's close button and File > Quit ask "Close the editor?" when
      the project changed in this session (its signature differs from when it was opened) or an
      export / Audacity import is running; nothing to lose otherwise, so it closes at once.

- [x] Inspector scrolls (Broky window scroll: the tabs measure their contents; drawing stays
      clipped to the window). Track list: volume typed in % (Enter / click elsewhere saves),
      volume in dB under the name, Mute, Up/Down, Place, Del sized to their text.
- [x] Volumes in dB: track volume typed in dB (-60 = silence .. +6) with -1 / +1 buttons and
      the % beside; clip gain typed in dB (.. +12); lanes label clips with their gain in dB.
- [x] Dialogs (Close, prompts, media moves) take clicks over windows: Broky refuses clicks on
      controls outside windows while the cursor is over one, so the window list is hidden from
      that check while dialogs draw. GUI check: the Close button takes the mouse over a window.

## Broky GUI as a submodule, latest version, one font (user request: "fuentes raras y estilos")

- [x] `lib/broky` is a submodule of equilaterus/imKairos (was a vendored copy of
      Broky-s-Toolkit/gui 9728d83), pinned at the same commit; only its `art/broky` submodule is
      fetched, not its `3rd/raylib`.
- [x] Submodule at imKairos `main` 892253a (centered text in buttons and tabs, window lifecycle,
      a window menu on each title's arrow: Minimize / Maximize, double click on the title).
      Broky's Maximize (menu or double click) toggles the editor's own Max, over the window's
      monitor and saved in the workspace; Broky's minimize is kept (not saved: windows open
      shown) and the Windows menu marks a minimized window and brings it back.
      GUI checks: Broky's Maximize, Maximize again, minimize and back.
- [x] Submodule at imKairos `main` 3033851 (05-A: the wheel over an open dropdown does not scroll
      what is under it; 05-B: Broky drops the focus and closes the dropdown of controls a frame
      does not draw). The prompt dialog keeps its input focused by setting the focus before
      drawing it: set after, Broky dropped it every frame, and a click on the dialog's background
      left the input without focus for good.
- [x] The submodule moved from `lib/broky` to `3rd/imKairos` (the library's name now); the build,
      the art lookup at startup and the docs use the new path.
- [x] The code and docs call the library imKairos (was Broky): `LoadImKairosSetup`,
      `Win_ByImKairos`. Its art folder keeps its name, `art/broky`; older entries above keep
      the old name.
- [x] One font: ShareTech everywhere, the editor and Broky's windows, title bars and menus (they
      drew with the raylib font). Unifont was tried (b5a14fc) and dropped: 16 px is too small to
      read on these screens. `Label` / `LabelWidth` take one of two sizes, `TEXT_NORMAL` (0.8)
      or `TEXT_SMALL` (0.65), instead of 9 (Broky's controls draw at 1.0); only the
      audio-only banner of a player sizes itself to the window.
- [x] Broky's grid instead of the hand-made Take* layout (135 uses, gone with the helpers):
      `// > LAYOUT` helpers (GridRow, GridCols, GridRest, GridBegin/GridEnd, ListBegin,
      GridNextCells); unequal parts are whole cells (labels 1 of 3, a preset's Load 5 of 9...),
      lists scroll on their own grid, dialogs only place their box by hand. Text-sized buttons
      (toolbar) take fine cells of 20 px; the track rows are 8 equal cells. Toolbar buttons no
      longer cut their text (they were measured at the label size, drawn at 1.0).
- [ ] Next (not started): theme colours instead of raylib colours (GOLD, SKYBLUE, RED... about
      90 uses).
- [x] Window z-order through Broky's lifecycle API (`GUI_SetWindowZ`, `GUI_RestoreWindow`,
      `GUI_CountWindows`, `GUI_GetWindowZ`), not by editing `z_index` (loading a workspace still
      writes the whole saved order at once).

## Possible follow-ups

- UI scale (F7/F8) is one value for every monitor and is not saved; persist it in the workspace.

- Pause players whose window is fully covered (performance).
- Keyboard shortcut to dock the focused window into the next free slot.

## Notes

- Cap memory in experiments with `systemd-run --user --scope -q -p MemoryMax=8G -p MemorySwapMax=0`,
  not `ulimit -v` (x264 reserves large virtual areas).
- Never `pkill -f` a pattern that matches the tool shell; filter `ps -C ffmpeg`.
