# Flat Video Editor
#   make            build bin/video
#   make test       build and run unit + functional tests
#   make test-gui   GUI smoke test (needs a display; run after make test)
#   make run        open the GUI (PROJECT=path/to/project)
#   make clean

CC      ?= cc
CFLAGS  ?= -O2 -g
WARN     = -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation
STD      = -std=c99 -D_GNU_SOURCE
DEPS     = -MMD -MP

# raylib: system install through pkg-config, or RAYLIB_DIR=/path/to/raylib (built in src/)
ifdef RAYLIB_DIR
RAYLIB_CFLAGS = -I$(RAYLIB_DIR)/src
RAYLIB_LIBS   = -L$(RAYLIB_DIR)/src -Wl,-rpath,$(RAYLIB_DIR)/src -lraylib
else ifneq ($(wildcard lib/raylib/src/raylib.h),)
RAYLIB_CFLAGS = -Ilib/raylib/src
RAYLIB_LIBS   = -Llib/raylib/src -Wl,-rpath,$(abspath lib/raylib/src) -lraylib
else
RAYLIB_CFLAGS = $(shell pkg-config --cflags raylib)
RAYLIB_LIBS   = $(shell pkg-config --libs raylib) -Wl,-rpath,$(shell pkg-config --variable=libdir raylib)
endif
LIBS = $(RAYLIB_LIBS) -lX11 -lXinerama -lm -lpthread -ldl

ENGINE  = util ini media moves tag block timeline snap album project ffmpeg source frames peaks viewport layout workspace cli
APP     = player x11win gui main
ENGINE_OBJ = $(ENGINE:%=bin/obj/%.o)
APP_OBJ    = $(APP:%=bin/obj/%.o)

all: bin/video

bin/video: $(ENGINE_OBJ) $(APP_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

bin/obj/%.o: src/%.c | bin/obj
	$(CC) $(STD) $(CFLAGS) $(WARN) $(DEPS) $(RAYLIB_CFLAGS) -Isrc -c $< -o $@

# imKairos is a header-only "unity" library: it is compiled into gui.o only.
bin/obj/gui.o: src/gui.c | bin/obj
	$(CC) $(STD) $(CFLAGS) $(WARN) -Wno-unused-function -Wno-sign-compare -Wno-missing-field-initializers $(DEPS) \
		$(RAYLIB_CFLAGS) -Isrc -I3rd/imKairos -c $< -o $@

bin/obj:
	mkdir -p bin/obj

# Tests
bin/test_engine: tst/test_engine.c $(ENGINE_OBJ)
	$(CC) $(STD) $(CFLAGS) $(WARN) -Isrc -o $@ $^ -lm -lpthread

bin/test_player: tst/test_player.c $(ENGINE_OBJ) bin/obj/player.o
	$(CC) $(STD) $(CFLAGS) $(WARN) $(RAYLIB_CFLAGS) -Isrc -o $@ $^ $(LIBS)

test: bin/video bin/test_engine bin/test_player
	sh tst/run_tests.sh

# Opens a window: plays the test project's timeline, saves a screenshot, quits.
test-gui: bin/video
	@test -d "tst/work/my video's [project]" || { echo "run 'make test' first"; exit 1; }
	rm -rf "tst/work/my video's [project]/workspace"
	VIDEO_PASSKEY=123 VIDEO_GUI_AUTOTEST=$(abspath tst/work/gui.png) ./bin/video gui "tst/work/my video's [project]" > tst/work/gui.log
	@cat tst/work/gui.log; ! grep -q "^FAIL" tst/work/gui.log && test "$$(grep -c '^ok   gui' tst/work/gui.log)" -eq 18
	@test -s tst/work/gui.png && echo "ok   gui screenshot: tst/work/gui.png"
	@grep -q "^source_type=timeline$$" "tst/work/my video's [project]/workspace/windows/player001.ini" && echo "ok   gui default player shows the timeline"
	@grep -q "^enabled=true$$" "tst/work/my video's [project]/workspace/windows/player002.ini" && echo "ok   gui second player saved with A/B repeat"
	@grep -q "^player=player001$$" "tst/work/my video's [project]/workspace/windows/timeline001.ini" && echo "ok   gui timeline window linked to its player"
	@grep -q "^slot=top_left$$" "tst/work/my video's [project]/workspace/windows/player002.ini" && echo "ok   gui front player docked into the first slot"
	@grep -q "^import_copy=true$$" "tst/work/my video's [project]/workspace/active.ini" && echo "ok   gui Copy into project saved in the workspace"

# Final acceptance scenario: two GUI sessions plus an export (needs a display; after make test).
test-acceptance: bin/video
	sh tst/run_acceptance.sh

run: bin/video
	./bin/video gui $(PROJECT)

clean:
	rm -rf bin/obj bin/video bin/test_engine bin/test_player

.PHONY: all test test-gui test-acceptance run clean
-include $(wildcard bin/obj/*.d)
