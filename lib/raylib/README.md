# raylib

The Makefile uses raylib in this order:

1. `make RAYLIB_DIR=/path/to/raylib` — a raylib source tree built in `src/` (`libraylib.so`).
2. `lib/raylib/src/raylib.h` — a raylib checkout placed here (e.g. `git clone --depth 1 -b 5.5 https://github.com/raysan5/raylib lib/raylib && make -C lib/raylib/src RAYLIB_LIBTYPE=SHARED`).
3. The system install found by `pkg-config raylib` (the default; developed against raylib 5.5).

Only this README is versioned here, to avoid duplicating raylib in the repository.
