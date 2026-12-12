# AGENTS.md

Flat Video Editor: C99 + raylib + imKairos, FFmpeg/FFprobe as subprocesses.

## Build and test

```sh
make            # bin/video
make test       # must pass before committing (needs ffmpeg/ffprobe)
make test-gui   # optional, needs a display
```

Commit and push every completed change (after `make test` passes), in small focused commits.

## Layout

- `src/` engine (`util ini media moves tag block timeline snap project ffmpeg source frames peaks viewport layout workspace`),
  `player.c`, `x11win.c`, `cli.c`, `gui.c`, `main.c`
- `tst/` `test_engine.c`, `test_player.c`, `run_tests.sh` (functional, verifies exports with ffprobe)
- `3rd/imKairos/` imKairos GUI library, submodule of equilaterus/imKairos (with its `art/broky` submodule, not its
  `3rd/raylib`), unchanged. Only `src/gui.c` includes it
- `docs/` details: architecture, project-format, ffmpeg, playback, player, workspace,
  workspace-format, monitor-layouts, cli, testing, import-audacity
- `tools/import_aup3.py` Audacity session importer (Python stdlib; writes through the CLI),
  tested by `tst/test_import_aup3.py` from `make test`
- `PROGRESS.md` status of the work; update it with each step. Pending tasks are listed there and
  specified in `docs/task-*.md` (e.g. `docs/task-compositor-ux.md`)

## Rules

- The engine must not depend on raylib; CLI and GUI call the same engine functions.
- Project files are the source of truth: save every change immediately with atomic writes, keep
  unknown keys and comments (use `Ini_LoadOrEmpty` + `Ini_Set`, never rewrite from scratch).
- Never modify the contents of media files or delete them; never silently drop project data.
  The only file operations on media are `Media_Move` (`media move`, an explicit user action) and
  replaying those moves from `moves.ini` on another computer (`Moves_Apply`): rename(2) on the
  same disk, never overwriting, never copy + delete.
- Times are `int64_t` milliseconds. IDs follow `Util_IsValidId`.
- Subprocesses: argv arrays via `Ffmpeg_Spawn`, paths as `file:<path>`, never a shell.
- Engine functions return `bool` and set `Error_Set(...)`.
- Style follows imKairos: `Module_Function`, `lower_snake_case` variables, brace on its own line for
  functions, `// > SECTION` / `// < SECTION` markers, readable step-by-step code.
- Lay out controls on imKairos' grid (`// > LAYOUT` in `src/gui.c`: `GridRow`, `GridCols`, `GridRest`,
  `GridBegin`/`GridEnd`, `ListBegin`), not with rectangles cut by hand; unequal parts are whole
  cells. Only the video picture, scrub bar, timeline lanes, waveforms and a dialog's box are placed
  by hand. Text uses `TEXT_NORMAL` or `TEXT_SMALL`.
- Do not invent imKairos APIs: read `3rd/imKairos/src/*.h` (upstream: github.com/equilaterus/imKairos). Do not modify imKairos:
  fix it upstream, then move the submodule.
- Update `docs/project-format.md` and `docs/cli.md` when the format or commands change, and
  `docs/workspace-format.md` when workspace files change.
