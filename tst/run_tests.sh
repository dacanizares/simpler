#!/bin/sh
# Functional tests: generates small fixtures with FFmpeg, drives the real CLI,
# and verifies exported files with FFprobe. Run with `make test`.
set -u

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
V="$ROOT/bin/video"
WORK="${TEST_WORK_DIR:-$ROOT/tst/work}"
FX="$WORK/fixtures dir"
PASS=0
FAIL=0

ok()   { PASS=$((PASS + 1)); echo "ok   $1"; }
bad()  { FAIL=$((FAIL + 1)); echo "FAIL $1"; }
check() { # check "description" command...
    desc=$1; shift
    if "$@" >/dev/null 2>&1; then ok "$desc"; else bad "$desc"; fi
}
expect_code() { # expect_code CODE "description" command...
    want=$1; desc=$2; shift 2
    "$@" >/dev/null 2>&1
    got=$?
    if [ "$got" -eq "$want" ]; then ok "$desc (exit $got)"; else bad "$desc (expected exit $want, got $got)"; fi
}
near() { # near VALUE EXPECTED TOLERANCE
    awk -v v="$1" -v e="$2" -v t="$3" 'BEGIN { d = v - e; if (d < 0) d = -d; exit !(d <= t) }'
}
probe() { # probe FILE STREAM ENTRY
    ffprobe -v error -select_streams "$2" -show_entries "$3" -of default=nw=1:nk=1 "$1" | head -n 1
}
format_duration() { ffprobe -v error -show_entries format=duration -of default=nw=1:nk=1 "$1"; }
frame_count() { ffprobe -v error -count_frames -select_streams v:0 -show_entries stream=nb_read_frames -of default=nw=1:nk=1 "$1"; }
center_rgb() { # center_rgb FILE SECONDS -> "R G B" of the average colour
    ffmpeg -v error -ss "$2" -i "$1" -frames:v 1 -vf "scale=1:1,format=rgb24" -f rawvideo - | od -An -tu1 | tr -s ' ' | sed 's/^ //'
}
max_volume() { # max_volume FILE START DURATION -> dB
    ffmpeg -v info -ss "$2" -t "$3" -i "$1" -vn -af volumedetect -f null - 2>&1 | sed -n 's/.*max_volume: \(-*[0-9.inf]*\) dB.*/\1/p'
}

for tool in ffmpeg ffprobe; do
    command -v "$tool" >/dev/null 2>&1 || { echo "$tool is required"; exit 1; }
done
[ -x "$V" ] || { echo "build first: make"; exit 1; }

rm -rf "$WORK"
mkdir -p "$FX"

echo "# fixtures"
gen() { ffmpeg -v error -y "$@" || { echo "fixture generation failed"; exit 1; }; }
# 640x360 @ 30 fps, 440 Hz stereo 48 kHz, 6 s
gen -f lavfi -i "testsrc=size=640x360:rate=30" -f lavfi -i "sine=frequency=440:sample_rate=48000" \
    -t 6 -ac 2 -c:v libx264 -pix_fmt yuv420p -c:a aac -shortest "$FX/cam one.mp4"
# 1280x720 @ 25 fps, mono 44.1 kHz, 5 s
gen -f lavfi -i "testsrc2=size=1280x720:rate=25" -f lavfi -i "sine=frequency=880:sample_rate=44100" \
    -t 5 -ac 1 -c:v libx264 -pix_fmt yuv420p -c:a aac -shortest "$FX/cam2.mp4"
# Portrait 360x640 @ 24 fps, no audio, 4 s
gen -f lavfi -i "smptebars=size=360x640:rate=24" -t 4 -c:v libx264 -pix_fmt yuv420p "$FX/bars no audio.mp4"
# Solid colours for content checks
gen -f lavfi -i "color=c=red:s=320x180:r=30" -f lavfi -i "sine=frequency=300:sample_rate=48000" \
    -t 2 -c:v libx264 -pix_fmt yuv420p -c:a aac -shortest "$FX/red.mp4"
gen -f lavfi -i "color=c=blue:s=640x360:r=24" -t 2 -c:v libx264 -pix_fmt yuv420p "$FX/blue.mp4"
# Audio only: MP3, 600 Hz mono 44.1 kHz, 3 s
gen -f lavfi -i "sine=frequency=600:sample_rate=44100" -t 3 -c:a libmp3lame "$FX/song.mp3"
# Variable frame rate: 10 frames 100 ms apart, then frames 20 ms apart (nominal rate 50/1)
gen -f lavfi -i "testsrc=size=320x240:rate=50" -t 2 -vf "setpts='if(lt(N,10),N*0.1/TB,(1+(N-10)*0.02)/TB)'" \
    -fps_mode vfr -c:v libx264 -pix_fmt yuv420p "$FX/vfr.mp4"
ok "fixtures generated"

echo "# engine unit tests"
mkdir -p "$WORK/engine"
if "$ROOT/bin/test_engine" "$WORK/engine" > "$WORK/engine.log" 2>&1; then ok "test_engine"; else bad "test_engine"; grep FAIL "$WORK/engine.log"; fi

echo "# player tests"
if "$ROOT/bin/test_player" "$FX/red.mp4" "$FX/blue.mp4" "$FX/song.mp3" > "$WORK/player.log" 2>&1; then ok "test_player"; else bad "test_player"; grep FAIL "$WORK/player.log"; fi

echo "# cli workflow"
P="$WORK/my video's [project]"
expect_code 0 "project create (path with spaces and quotes)" "$V" project create "$P" --name "Test Video"
expect_code 1 "project create refuses an existing project" "$V" project create "$P"
check "project layout" test -f "$P/project.ini" -a -d "$P/media" -a -d "$P/blocks" -a -d "$P/timelines" -a -f "$P/timelines/main.ini"
cd "$P" || exit 1

expect_code 0 "import two files by reference" "$V" import "$FX/cam one.mp4" "$FX/cam2.mp4"
expect_code 0 "import with --copy and --id" "$V" import "$FX/bars no audio.mp4" --copy --id bars
expect_code 0 "import red/blue" "$V" import "$FX/red.mp4" "$FX/blue.mp4"
check "copied media lives in media/" test -f "media/bars no audio.mp4"
check "original media untouched" test -f "$FX/bars no audio.mp4"
check "media ini has stable id"       grep -q "^id=cam_one$" media/cam_one.ini
check "metadata: width"               grep -q "^width=640$" media/cam_one.ini
check "metadata: fps"                 grep -q "^fps=25/1$" media/cam2.ini
check "metadata: audio sample rate"   grep -q "^sample_rate=44100$" media/cam2.ini
check "metadata: duration"            grep -q "^duration_ms=6000$" media/cam_one.ini
check "video without audio has no [audio]" sh -c '! grep -q "^\[audio\]" media/bars.ini'
check "copied media stored relative"  grep -q "^file=bars no audio.mp4$" media/bars.ini
check "external media stored absolute" grep -q "^file=/" media/cam_one.ini
expect_code 0 "media list" "$V" media list
expect_code 0 "thumbnail" "$V" media thumb cam_one 1000 "$WORK/thumb.png"
check "thumbnail is a png" sh -c "ffprobe -v error -show_entries stream=codec_name -of csv=p=0 '$WORK/thumb.png' | grep -q png"

expect_code 0 "tag create" "$V" tag create interview --name "Entrevista"
expect_code 0 "tag create (no name)" "$V" tag create broll
expect_code 0 "media tag" "$V" media tag cam_one interview broll
expect_code 1 "media tag with an unknown tag refused" "$V" media tag cam_one nope
check "tags stored in the media ini" grep -q "^tags=interview,broll$" media/cam_one.ini
check "tag list stored in project.ini" grep -q "^interview=Entrevista$" project.ini
check "media list --tag filters" sh -c "'$V' media list --tag broll | grep -q '^cam_one ' && ! '$V' media list --tag broll | grep -q '^cam2 '"
expect_code 1 "deleting a used tag refused" "$V" tag delete broll
expect_code 0 "media untag" "$V" media untag cam_one broll
expect_code 0 "tag delete" "$V" tag delete broll
check "untag removed it from the ini" grep -q "^tags=interview$" media/cam_one.ini
expect_code 1 "passkey change needs the current one" "$V" project passkey 999 other
expect_code 0 "passkey change" "$V" project passkey 123 other
check "passkey stored only as a hash" sh -c '! grep -q "other" project.ini && grep -q "^passkey_sha256=" project.ini'
expect_code 0 "passkey back to 123" "$V" project passkey other 123

expect_code 0 "block create" "$V" block create cam_one intro 0 2000 --name "Intro"
expect_code 0 "block create (clock time)" "$V" block create cam2 scene01 0:01 0:03.5
expect_code 0 "block create (no audio, portrait)" "$V" block create bars ending 500 2000
expect_code 1 "block past media end refused" "$V" block create cam_one toolong 5000 7000
expect_code 1 "unknown media refused" "$V" block create nope x 0 1000
check "creating blocks made no video files" sh -c '[ "$(find . -name "*.mp4" | wc -l)" -eq 1 ]'
expect_code 0 "block split" "$V" block split scene01 2000
check "split made scene01_a" grep -q "^end_ms=2000$" blocks/scene01_a.ini
check "split made scene01_b" grep -q "^start_ms=2000$" blocks/scene01_b.ini
check "split left scene01 untouched" grep -q "^end_ms=3500$" blocks/scene01.ini
expect_code 0 "block duplicate" "$V" block duplicate scene01 scene02
expect_code 0 "block rename" "$V" block rename scene02 "Scene two"
expect_code 0 "block trim" "$V" block trim scene02 1500 3000
expect_code 0 "block list" "$V" block list

expect_code 0 "timeline append" "$V" timeline append main intro scene01 scene02 ending scene01
expect_code 0 "timeline move" "$V" timeline move main 5 1
check "move result" sh -c 'sed -n "/\[sequence\]/,/^\[/p" timelines/main.ini | grep -q "^0001=scene01$"'
expect_code 0 "timeline duplicate entry" "$V" timeline duplicate main 2
expect_code 0 "timeline remove" "$V" timeline remove main 3
check "remove keeps block" test -f blocks/intro.ini
expect_code 0 "timeline inspect" "$V" timeline inspect main
# main is now: scene01(2.5) intro(2.0) scene01(2.5) scene02(1.5) ending(1.5) = 10 s
TOTAL=$("$V" timeline inspect main | sed -n 's/.*entries, \([0-9:.]*\)$/\1/p')
check "timeline duration is 0:00:10.000 ($TOTAL)" test "$TOTAL" = "0:00:10.000"
check "resolve maps to the right media" sh -c "'$V' timeline resolve main 2600 | grep -q '^block=intro$' && '$V' timeline resolve main 2600 | grep -q '^source_ms=100$'"
expect_code 1 "resolve outside the timeline fails" "$V" timeline resolve main 999999
expect_code 0 "second timeline" "$V" timeline create alt --name "Alternative cut"
expect_code 0 "reuse blocks in second timeline" "$V" timeline append alt ending intro intro
expect_code 0 "timeline split entry (shared block -> new blocks)" "$V" timeline split alt 2 500
check "alt has 4 entries" sh -c "[ \$('$V' timeline inspect alt | grep -c '^ *[0-9] ') -eq 4 ]"
check "split of shared block did not change other uses" grep -q "^end_ms=2000$" blocks/intro.ini
expect_code 0 "timeline trim entry" "$V" timeline trim alt 1 600 1800
expect_code 1 "delete block in use refused" "$V" block delete ending
expect_code 0 "project validate" "$V" project validate
expect_code 2 "unknown command exit code" "$V" frobnicate
expect_code 1 "unknown block exit code" "$V" block info nothing
from_root() ( cd / && "$V" -C "$P" timeline list )
expect_code 0 "-C works from another directory" from_root
expect_code 0 "export --dry-run" "$V" export main --dry-run

echo "# export: multiple sources, resolutions, frame rates, no-audio, repeated blocks"
"$V" timeline set main width 640 >/dev/null
"$V" timeline set main height 360 >/dev/null
expect_code 0 "export main" "$V" export main "$WORK/out main.mp4"
OUT="$WORK/out main.mp4"
check "export is H.264"           test "$(probe "$OUT" v:0 stream=codec_name)" = "h264"
check "export is AAC"             test "$(probe "$OUT" a:0 stream=codec_name)" = "aac"
check "export size 640x360"       test "$(probe "$OUT" v:0 stream=width)x$(probe "$OUT" v:0 stream=height)" = "640x360"
check "export fps 30"             test "$(probe "$OUT" v:0 stream=r_frame_rate)" = "30/1"
check "export audio 48 kHz stereo" test "$(probe "$OUT" a:0 stream=sample_rate)/$(probe "$OUT" a:0 stream=channels)" = "48000/2"
FRAMES=$(frame_count "$OUT")
check "export has exactly 300 frames (10 s @ 30) [$FRAMES]" test "$FRAMES" = "300"
VDUR=$(probe "$OUT" v:0 stream=duration); ADUR=$(probe "$OUT" a:0 stream=duration)
check "video duration 10 s [$VDUR]" near "$VDUR" 10 0.04
check "audio duration matches video [$ADUR]" near "$ADUR" "$VDUR" 0.05
# scene01 0-2.5 (880 Hz), intro 2.5-4.5 (440 Hz), scene01 4.5-7, scene02 7-8.5, ending 8.5-10 (no audio)
VOL_TONE=$(max_volume "$OUT" 2.7 1.5); VOL_SILENT=$(max_volume "$OUT" 8.6 1.3)
check "tone where the source has audio [$VOL_TONE dB]" near "$VOL_TONE" -10 15
check "silence for the block without audio [$VOL_SILENT dB]" sh -c "[ '$VOL_SILENT' = '-inf' ] || awk 'BEGIN{exit !($VOL_SILENT < -60)}'"
check "partial file removed" test ! -e "$OUT.part"

echo "# export: content and sync with solid colours"
"$V" block create red red_a 0 1000 >/dev/null
"$V" block create blue blue_a 500 1500 >/dev/null
"$V" timeline create colors >/dev/null
"$V" timeline append colors red_a blue_a red_a >/dev/null
expect_code 0 "export colors at 320x240 25 fps" "$V" export colors "$WORK/colors.mp4" --width 320 --height 240 --fps 25 --crf 23 --preset veryfast
C="$WORK/colors.mp4"
check "colors size 320x240" test "$(probe "$C" v:0 stream=width)x$(probe "$C" v:0 stream=height)" = "320x240"
check "colors fps 25" test "$(probe "$C" v:0 stream=r_frame_rate)" = "25/1"
check "colors has 75 frames" test "$(frame_count "$C")" = "75"
RGB1=$(center_rgb "$C" 0.5); RGB2=$(center_rgb "$C" 1.5); RGB3=$(center_rgb "$C" 2.5)
check "0.5 s is red [$RGB1]"  sh -c "echo '$RGB1' | awk '{exit !(\$1 > 180 && \$3 < 80)}'"
check "1.5 s is blue [$RGB2]" sh -c "echo '$RGB2' | awk '{exit !(\$3 > 180 && \$1 < 80)}'"
check "2.5 s is red [$RGB3]"  sh -c "echo '$RGB3' | awk '{exit !(\$1 > 180 && \$3 < 80)}'"
V_RED=$(max_volume "$C" 0.1 0.8); V_BLUE=$(max_volume "$C" 1.1 0.8); V_RED2=$(max_volume "$C" 2.1 0.8)
check "audio tone under red [$V_RED dB]" near "$V_RED" -10 15
check "silence under blue (no audio) [$V_BLUE dB]" sh -c "[ '$V_BLUE' = '-inf' ] || awk 'BEGIN{exit !($V_BLUE < -60)}'"
check "tone back after blue [$V_RED2 dB]" near "$V_RED2" -10 15

echo "# export safety: parts and memory sentinel"
expect_code 0 "export colors in parts (1 entry per ffmpeg run)" "$V" export colors "$WORK/colors parts.mp4" --width 320 --height 240 --fps 25 --crf 23 --preset veryfast --max-inputs 1
CP="$WORK/colors parts.mp4"
check "parts export has 75 frames like the single run" test "$(frame_count "$CP")" = "75"
CPV=$(probe "$CP" v:0 stream=duration); CPA=$(probe "$CP" a:0 stream=duration)
check "parts export video 3 s [$CPV]" near "$CPV" 3 0.01
check "parts export audio matches video [$CPA]" near "$CPA" "$CPV" 0.01
check "parts export is H.264 + AAC" test "$(probe "$CP" v:0 stream=codec_name)/$(probe "$CP" a:0 stream=codec_name)" = "h264/aac"
P1=$(center_rgb "$CP" 0.5); P2=$(center_rgb "$CP" 1.5); P3=$(center_rgb "$CP" 2.5)
check "parts: 0.5 s is red [$P1]"  sh -c "echo '$P1' | awk '{exit !(\$1 > 180 && \$3 < 80)}'"
check "parts: 1.5 s is blue [$P2]" sh -c "echo '$P2' | awk '{exit !(\$3 > 180 && \$1 < 80)}'"
check "parts: 2.5 s is red [$P3]"  sh -c "echo '$P3' | awk '{exit !(\$1 > 180 && \$3 < 80)}'"
PV1=$(max_volume "$CP" 0.1 0.8); PV2=$(max_volume "$CP" 1.1 0.8); PV3=$(max_volume "$CP" 2.1 0.8)
check "parts: tone under red [$PV1 dB]" near "$PV1" -10 15
check "parts: silence under blue [$PV2 dB]" sh -c "[ '$PV2' = '-inf' ] || awk 'BEGIN{exit !($PV2 < -60)}'"
check "parts: tone back after blue [$PV3 dB]" near "$PV3" -10 15
# Frame timestamps stay regular across the joins (no gaps or overlaps)
GAPS=$(ffprobe -v error -select_streams v:0 -show_entries frame=pts_time -of csv=p=0 "$CP" | awk 'NR>1{d=$1-p; if (d>0.041||d<0.039) n++} {p=$1} END{print n+0}')
check "parts: no timestamp gaps at the joins [$GAPS]" test "$GAPS" = "0"
check "parts: temporary parts removed" sh -c "! ls '$WORK' | grep -q '\.part'"
expect_code 0 "export main in parts of 2 entries" "$V" export main "$WORK/main parts.mp4" --max-inputs 2
MP="$WORK/main parts.mp4"
check "main in parts has the same frames as the single run [$(frame_count "$MP")]" test "$(frame_count "$MP")" = "$FRAMES"
MPV=$(probe "$MP" v:0 stream=duration); MPA=$(probe "$MP" a:0 stream=duration)
check "main in parts: audio matches video [$MPV/$MPA]" near "$MPA" "$MPV" 0.01
"$V" export main --max-inputs 2 --dry-run > "$WORK/dry.txt"
check "dry run lists every part and the join" sh -c "grep -q '^# step 4 of 4$' '$WORK/dry.txt' && grep -q '^concat$' '$WORK/dry.txt'"
expect_code 4 "memory sentinel stops a run over the limit" "$V" export main "$WORK/never.mp4" --memory-limit 1
check "memory error says what to change" sh -c "'$V' export main '$WORK/never.mp4' --memory-limit 1 2>&1 | grep -q 'memory limit'"
check "stopped export leaves no output or parts" sh -c "! ls '$WORK' | grep -q 'never'"
expect_code 1 "max_inputs 0 refused" "$V" timeline set colors max_inputs 0
expect_code 0 "max_inputs stored per timeline" "$V" timeline set colors max_inputs 4
check "max_inputs written to the timeline" grep -q "^max_inputs=4$" timelines/colors.ini
check "default safety keys are not written" sh -c "! grep -q 'max_inputs\|memory_limit_mb' timelines/main.ini"

echo "# missing media and relink"
mv "$FX/cam2.mp4" "$FX/cam2 moved.mp4"
expect_code 3 "validate detects missing media" "$V" project validate
check "media list shows MISSING" sh -c "'$V' media list | grep cam2 | grep -q MISSING"
expect_code 1 "export refuses missing media" "$V" export main "$WORK/never.mp4"
check "no output for refused export" test ! -e "$WORK/never.mp4"
expect_code 0 "relink moved media" "$V" media relink cam2 "$FX/cam2 moved.mp4"
check "relinked id is stable" grep -q "^id=cam2$" media/cam2.ini
check "relinked path updated" grep -q "cam2 moved.mp4" media/cam2.ini
expect_code 0 "validate after relink" "$V" project validate

echo "# external edits"
sed -i 's/^end_ms=2000$/end_ms=1800/' blocks/intro.ini
echo "; edited by hand" >> blocks/intro.ini
check "hand edit visible to the cli" sh -c "'$V' block info intro | grep -q '^end_ms=1800$'"
sed -i 's/^\[sequence\]$/[sequence]\n0099=ending/' timelines/alt.ini
check "hand-added sequence entry is used" sh -c "'$V' timeline inspect alt | grep -q '^ *5 '"
"$V" block rename intro "Intro (edited)" >/dev/null
check "hand comment survives a save" grep -q "; edited by hand" blocks/intro.ini
cat > blocks/agent.ini <<'EOF'
[block]
id=agent
name=Written by an agent
media=cam_one
start_ms=3000
end_ms=4000
EOF
cat > timelines/agent.ini <<'EOF'
[timeline]
name=Agent cut

[sequence]
0001=agent
0002=red_a

[export]
width=320
height=180
fps=24
EOF
printf '[media]\nid=handwritten\nfile=%s\n' "$FX/red.mp4" > media/handwritten.ini
expect_code 0 "hand-written project files validate" "$V" project validate
check "minimal media ini gets probed on load" grep -q "^duration_ms=2000$" media/handwritten.ini
expect_code 0 "hand-written timeline exports" "$V" export agent "$WORK/agent.mp4"
check "agent export is 2 s [$(format_duration "$WORK/agent.mp4")]" near "$(format_duration "$WORK/agent.mp4")" 2.0 0.05
sed -i 's/^\[sequence\]$/[sequence]\n0003=ghost/' timelines/agent.ini
expect_code 3 "validate detects a missing block" "$V" project validate
expect_code 1 "export refuses a missing block" "$V" export agent "$WORK/never.mp4"
sed -i '/^0003=ghost$/d' timelines/agent.ini

echo "# frames, blocks from A/B ranges"
"$V" import "$FX/vfr.mp4" >/dev/null
FI=$("$V" frame media cam_one 1000)
check "frame info: 30 fps media at 1000 ms is frame 30" sh -c "echo '$FI' | grep -q '^frame_index=30$' && echo '$FI' | grep -q '^frame_index_exact=true$'"
check "frame info: has media, fps and size" sh -c "echo '$FI' | grep -q '^media=cam_one$' && echo '$FI' | grep -q '^fps=30/1$' && echo '$FI' | grep -q '^width=640$'"
FV=$("$V" frame media vfr 1050)
check "frame info: VFR frame index from real timestamps (12, not 52)" sh -c "echo '$FV' | grep -q '^frame_index=12$' && echo '$FV' | grep -q '^timestamp_ms=1040$'"
FV2=$("$V" frame media vfr 550)
check "frame info: VFR slow part (frame 5 at 500 ms)" sh -c "echo '$FV2' | grep -q '^frame_index=5$' && echo '$FV2' | grep -q '^timestamp_ms=500$'"
FT=$("$V" frame timeline colors 1100)
check "frame info: timeline time resolves to the source media" sh -c "echo '$FT' | grep -q '^media=blue$' && echo '$FT' | grep -q '^requested_ms=600$' && echo '$FT' | grep -q '^timeline_ms=1100$' && echo '$FT' | grep -q '^entry=2$'"
BEFORE=$(ls blocks | wc -l)
expect_code 0 "block from-range on a media" "$V" block from-range media red 250 1250 --name "Red AB"
check "media A/B block is exact" grep -q "^end_ms=1250$" blocks/red_ab.ini
expect_code 0 "block from-range across timeline sources" "$V" block from-range timeline colors 500 1700
check "timeline A/B made one block per source fragment" sh -c "[ \$(( \$(ls blocks | wc -l) - $BEFORE )) -eq 3 ]"
check "timeline fragment 1: red 500..1000" sh -c "grep -q '^media=red$' blocks/red_a_ab.ini && grep -q '^start_ms=500$' blocks/red_a_ab.ini && grep -q '^end_ms=1000$' blocks/red_a_ab.ini"
check "timeline fragment 2: blue 500..1200" sh -c "grep -q '^media=blue$' blocks/blue_a_ab.ini && grep -q '^start_ms=500$' blocks/blue_a_ab.ini && grep -q '^end_ms=1200$' blocks/blue_a_ab.ini"
expect_code 1 "inverted A/B range refused" "$V" block from-range timeline colors 1700 500
check "blocks from ranges made no video files" sh -c '[ "$(find . -name "*.mp4" | wc -l)" -eq 1 ]'
"$V" timeline create ab >/dev/null
"$V" timeline append ab red_ab red_a_ab blue_a_ab >/dev/null
expect_code 0 "A/B blocks export" "$V" export ab "$WORK/ab.mp4"
# red_ab 1.0 s + red_a_ab 0.5 s + blue_a_ab 0.7 s
check "A/B export is 2.2 s [$(format_duration "$WORK/ab.mp4")]" near "$(format_duration "$WORK/ab.mp4")" 2.2 0.05

echo "# audio only"
expect_code 0 "import an MP3" "$V" import "$FX/song.mp3" --id song
check "MP3 media has audio and no video" sh -c "'$V' media info song | grep -q '^video=no$'"
expect_code 0 "block from the MP3" "$V" block create song song_mid 500 2500
"$V" timeline create music >/dev/null
"$V" timeline append music song_mid red_ab >/dev/null
expect_code 0 "export a timeline with an audio-only block" "$V" export music "$WORK/music.mp4"
check "audio-only block exports as 2 s of black with sound [$(format_duration "$WORK/music.mp4")]" near "$(format_duration "$WORK/music.mp4")" 3.0 0.05
check "export with an audio-only block has video and audio" sh -c "[ \"\$(ffprobe -v error -show_entries stream=codec_type -of csv=p=0 '$WORK/music.mp4' | sort | tr '\\n' ' ')\" = 'audio video ' ]"

echo "# workspace"
expect_code 0 "workspace show (empty)" "$V" workspace show
expect_code 0 "add a looping player" "$V" workspace add-player media cam_one --at 1200 --a 1000 --b 2000 --repeat --monitor monitor02 --slot top_left --mode edit
expect_code 0 "add a timeline player" "$V" workspace add-player timeline main --volume 0.35
expect_code 1 "invalid A/B range refused" "$V" workspace add-player media cam_one --a 2000 --b 1000
expect_code 1 "unknown source refused" "$V" workspace add-player media nothing
expect_code 0 "set monitor layout" "$V" workspace monitor monitor02 layout grid_2x2
expect_code 1 "unknown layout refused" "$V" workspace monitor monitor02 layout nope
check "player file written" grep -q "^a_ms=1000$" workspace/windows/player001.ini
check "player mode and slot" sh -c "grep -q '^mode=edit$' workspace/windows/player001.ini && grep -q '^slot=top_left$' workspace/windows/player001.ini"
check "per-player volume" grep -q "^volume=0.3500$" workspace/windows/player002.ini
check "new players start muted and repeating" sh -c "grep -q '^muted=true$' workspace/windows/player002.ini && grep -q '^enabled=true$' workspace/windows/player002.ini"
expect_code 0 "add a player with sound, no repeat" "$V" workspace add-player media cam_one --id loud --sound --no-repeat
check "--sound and --no-repeat saved" sh -c "grep -q '^muted=false$' workspace/windows/loud.ini && grep -q '^enabled=false$' workspace/windows/loud.ini"
expect_code 0 "remove that player" "$V" workspace remove loud
check "monitor layout in active.ini" sh -c "sed -n '/\[monitor.monitor02\]/,/^\[/p' workspace/active.ini | grep -q '^layout=grid_2x2$'"
expect_code 0 "workspace validates" "$V" workspace validate
mkdir -p workspace/layouts
cat > workspace/layouts/wide.ini <<'LAYOUT'
[layout]
id=wide
name=Wide and narrow

[slot.wide]
x=0
y=0
width=0.8
height=1

[slot.narrow]
x=0.8
y=0
width=0.2
height=1
LAYOUT
check "hand-written layout is listed" sh -c "'$V' workspace layouts | grep -q '^wide .*2 slot(s) (custom): wide narrow'"
expect_code 0 "use the custom layout" "$V" workspace monitor monitor01 layout wide
mkdir -p workspace/players   # legacy folder of older workspaces
cat > workspace/players/agent.ini <<'PLAYER'
; written by a script
[player]
source_type=block
source=intro
mode=compact

[playback]
position_ms=500
volume=0.5

[crop]
enabled=true
x=0.25
y=0.25
width=0.5
height=0.5

[window]
monitor=monitor01
docked=true
slot=narrow
PLAYER
check "hand-written player is loaded" sh -c "'$V' workspace show | grep -q 'agent .*source=block:intro.*crop=0.25,0.25,0.50,0.50'"
expect_code 0 "workspace with hand-written files validates" "$V" workspace validate
expect_code 0 "save preset" "$V" workspace preset save analysis
"$V" workspace remove player001 >/dev/null
check "removing a window removes its file" test ! -e workspace/windows/player001.ini
check "preset keeps its snapshot" test -f workspace/presets/analysis/windows/player001.ini
check "legacy players/ file moved to windows/" sh -c "test -f workspace/windows/agent.ini && test ! -e workspace/players"
check "script comment survives saves" grep -q "; written by a script" workspace/windows/agent.ini
check "moved player file names its type" grep -q "^type=player$" workspace/windows/agent.ini
expect_code 0 "load preset" "$V" workspace preset load analysis
check "preset restored the player" sh -c "'$V' workspace show | grep -q 'player001 .*ab=1000..2000 repeat'"
check "preset list" sh -c "'$V' workspace preset list | grep -q '^analysis$'"
check "preset saved without a name gets a default one" sh -c "'$V' workspace preset save | grep -q '^saved preset preset01$'"
check "several presets are listed" sh -c "'$V' workspace preset save review >/dev/null && [ \"\$('$V' workspace preset list | tr '\\n' ' ')\" = 'analysis preset01 review ' ]"
expect_code 1 "preset name must be an id" "$V" workspace preset save "../x"
check "saved preset becomes the current one" sh -c "'$V' workspace show | grep -q '^preset=review$'"
expect_code 0 "rename preset" "$V" workspace preset rename review final
check "renaming the current preset follows it" sh -c "'$V' workspace show | grep -q '^preset=final$'"
expect_code 1 "rename to a name in use refused" "$V" workspace preset rename final analysis
expect_code 0 "load preset makes it current" "$V" workspace preset load preset01
check "loaded preset is current" sh -c "'$V' workspace show | grep -q '^preset=preset01$'"
expect_code 0 "delete preset" "$V" workspace preset delete preset01
check "deleting the current preset clears it" sh -c "'$V' workspace show | grep -q '^preset=$'"
check "presets after rename and delete" sh -c "[ \"\$('$V' workspace preset list | tr '\\n' ' ')\" = 'analysis final ' ]"
check "deleted preset folder is gone" test ! -e workspace/presets/preset01
mkdir -p workspace/presets/old/players
printf '[workspace]\nname=Old\n' > workspace/presets/old/active.ini
printf '[player]\nid=player001\nsource_type=media\nsource=cam_one\n' > workspace/presets/old/players/player001.ini
check "preset in the old players/ format loads" sh -c "'$V' workspace preset load old | grep -q loaded && '$V' workspace show | grep -q 'player001 .*source=media:cam_one'"
expect_code 0 "delete a preset in the old format" "$V" workspace preset delete old
check "old-format preset folder is gone" test ! -e workspace/presets/old
printf '[player]\nsource_type=media\nsource=ghost\n' > workspace/windows/ghost.ini
expect_code 3 "validate reports a player with an unknown source" "$V" workspace validate
check "invalid player is kept, not dropped" sh -c "'$V' workspace show | grep -q 'ghost'"
rm workspace/windows/ghost.ini
printf '[window]\ntype=spaceship\n' > workspace/windows/broken.ini
"$V" workspace set name Kept >/dev/null
check "a window file of unknown type is never removed" test -f workspace/windows/broken.ini
rm workspace/windows/broken.ini
check "workspace is plain text" sh -c '! grep -rIL . workspace | grep -q .'
check "workspace operations never touched media" sh -c '[ "$(find . -name "*.mp4" | wc -l)" -eq 1 ]'

echo "# library maintenance"
L="$WORK/library project"
"$V" project create "$L" >/dev/null
mkdir -p "$L/footage/day 1" "$L/footage/day 2" "$L/cache"
cp "$FX/red.mp4" "$L/footage/day 1/take one.mp4"
cp "$FX/blue.mp4" "$L/footage/day 2/take two.mp4"
cp "$FX/song.mp3" "$L/footage/music.mp3"
cp "$FX/red.mp4" "$L/cache/generated.mp4"
printf 'not media\n' > "$L/footage/notes.txt"
check "scan imports every media file in subfolders" sh -c "'$V' -C '$L' media scan | grep -q '^scan: 3 imported, 0 already'"
check "scan skips cache/ and non-media files" sh -c "[ \"\$('$V' -C '$L' media list | wc -l)\" -eq 3 ]"
check "scan again imports nothing new" sh -c "'$V' -C '$L' media scan | grep -q '^scan: 0 imported, 3 already'"
"$V" -C "$L" block create take_one shot 0 1500 >/dev/null
"$V" -C "$L" block create take_two other 0 1000 >/dev/null
"$V" -C "$L" timeline append main shot other shot >/dev/null
"$V" -C "$L" workspace add-player media take_one >/dev/null
printf '; my note\n' >> "$L/media/take_one.ini"
expect_code 0 "rename a media id" "$V" -C "$L" media rename take_one red_take
check "renamed media keeps its INI notes, old INI gone" sh -c "grep -q '; my note' '$L/media/red_take.ini' && test ! -e '$L/media/take_one.ini'"
check "blocks follow a renamed media" grep -q "^media=red_take$" "$L/blocks/shot.ini"
check "players follow a renamed media" grep -q "^source=red_take$" "$L/workspace/windows/player001.ini"
expect_code 1 "rename to an id in use is refused" "$V" -C "$L" media rename red_take take_two
expect_code 0 "move a media file" "$V" -C "$L" media move red_take "footage/sorted/red.mp4"
check "moved file is at the new place, not the old one" sh -c "test -f '$L/footage/sorted/red.mp4' && test ! -e '$L/footage/day 1/take one.mp4'"
check "media points at the moved file" grep -q "^file=../footage/sorted/red.mp4$" "$L/media/red_take.ini"
expect_code 1 "move never overwrites" "$V" -C "$L" media move take_two "footage/sorted/red.mp4"
check "a refused move leaves the file alone" test -f "$L/footage/day 2/take two.mp4"
expect_code 0 "project validates after rename and move" "$V" -C "$L" project validate
mv "$L/footage/day 2/take two.mp4" "$L/footage/moved by hand.mp4"
mkdir -p "$L/elsewhere" && mv "$L/footage/moved by hand.mp4" "$L/elsewhere/take two.mp4"
expect_code 3 "a file moved by hand is missing" "$V" -C "$L" project validate
check "find-missing relinks it by name" sh -c "'$V' -C '$L' media find-missing | grep -q '^find-missing: 1 relinked, 0 still missing'"
expect_code 0 "project validates after find-missing" "$V" -C "$L" project validate
check "moves log records the move, relative to the project" sh -c "grep -q '^from=footage/day 1/take one.mp4$' '$L/moves.ini' && grep -q '^to=footage/sorted/red.mp4$' '$L/moves.ini'"
check "moves log: done on this computer" sh -c "'$V' -C '$L' media moves | grep -q 'is at move.1; 0 moved now, 0 pending'"

# Moves replayed on another computer: a copy of the library before the moves gets the INIs
# and moves.ini (not cache/), and replays the moves (renames only).
M1="$WORK/moves pc1"; M2="$WORK/moves pc2"
rm -rf "$M1" "$M2"; mkdir -p "$M1/lib"
cp "$FX/red.mp4" "$FX/blue.mp4" "$FX/cam one.mp4" "$M1/lib/"
"$V" project create "$M1" >/dev/null
"$V" -C "$M1" import "$M1/lib/red.mp4" "$M1/lib/blue.mp4" "$M1/lib/cam one.mp4" >/dev/null
"$V" -C "$M1" media relink cam_one "$M1/lib/blue.mp4" >/dev/null
cp -a "$M1" "$M2"; rm -rf "$M2/cache"
expect_code 0 "move into a new folder given with a trailing /" "$V" -C "$M1" media move red "sorted/"
check "the file kept its name in the new folder" test -f "$M1/sorted/red.mp4"
expect_code 0 "a second move of the same file" "$V" -C "$M1" media move red "sorted/red final.mp4"
expect_code 0 "move a file two media share" "$V" -C "$M1" media move blue "clips/blue.mp4"
check "both media of a shared file follow it" sh -c "grep -q '^file=../clips/blue.mp4$' '$M1/media/blue.ini' && grep -q '^file=../clips/blue.mp4$' '$M1/media/cam_one.ini'"
cp "$M1/media/"*.ini "$M2/media/"; cp "$M1/moves.ini" "$M2/"
check "the other computer sees the moves pending" sh -c "'$V' -C '$M2' media moves | grep -q 'is at move.0; 0 moved now, 3 pending'"
expect_code 0 "the other computer replays the moves" "$V" -C "$M2" media moves apply
check "replayed: files at their new places, nothing copied" sh -c "test -f '$M2/sorted/red final.mp4' && test -f '$M2/clips/blue.mp4' && test ! -e '$M2/lib/red.mp4' && test ! -e '$M2/sorted/red.mp4'"
check "replay is noted for this computer" grep -q "^applied=3$" "$M2/cache/moves-local.ini"
expect_code 0 "project validates after the replay" "$V" -C "$M2" project validate
expect_code 0 "a second replay does nothing" "$V" -C "$M2" media moves apply
# A conflict (a file at both places) and a missing file are reported, never overwritten.
M3="$WORK/moves pc3"; rm -rf "$M3"; mkdir -p "$M3/lib" "$M3/clips"
cp -a "$M1/project.ini" "$M1/media" "$M1/moves.ini" "$M3/"
cp "$FX/red.mp4" "$FX/blue.mp4" "$M3/lib/"; cp "$FX/red.mp4" "$M3/clips/blue.mp4"
rm "$M3/lib/red.mp4"
expect_code 3 "conflicts and missing files are reported" "$V" -C "$M3" media moves apply
check "a conflict leaves both files" sh -c "test -f '$M3/lib/blue.mp4' && test -f '$M3/clips/blue.mp4' && cmp -s '$M3/clips/blue.mp4' '$FX/red.mp4'"
check "the report lists the conflict and the missing entries" sh -c "grep -q '^CONFLICT move.3' '$M3/cache/moves-report.txt' && grep -q '^MISSING move.1' '$M3/cache/moves-report.txt'"
expect_code 0 "mark a conflict done by hand" "$V" -C "$M3" media moves done 3
check "a marked entry counts as done" sh -c "'$V' -C '$M3' media moves | grep -q 'move.3 *done'"
gen -i "$FX/red.mp4" -t 1 -c copy "$WORK/short red.mp4"
expect_code 1 "replace with a file shorter than a block is refused" "$V" -C "$L" media replace red_take "$WORK/short red.mp4"
check "a refused replace keeps the media file" grep -q "^file=../footage/sorted/red.mp4$" "$L/media/red_take.ini"
expect_code 0 "replace with a better file" "$V" -C "$L" media replace red_take "$FX/cam one.mp4"
check "replaced media has the new picture size, blocks unchanged" sh -c "'$V' -C '$L' media info red_take | grep -q '^width=640$' && grep -q '^end_ms=1500$' '$L/blocks/shot.ini'"
check "the old file is still on disk after replace" test -f "$L/footage/sorted/red.mp4"
check "block replace swaps every use" sh -c "'$V' -C '$L' block replace shot other | grep -q 'in 2 compositor entries' && [ \"\$(grep -c '=other$' '$L/timelines/main.ini')\" -eq 3 ]"
expect_code 0 "export after library maintenance" "$V" -C "$L" export main "$WORK/library.mp4"

echo "# layered tracks"
T="$WORK/tracks project"
"$V" project create "$T" >/dev/null
"$V" -C "$T" import "$FX/red.mp4" --id red >/dev/null
"$V" -C "$T" import "$FX/blue.mp4" --id blue >/dev/null
"$V" -C "$T" import "$FX/song.mp3" --id song >/dev/null
"$V" -C "$T" block create red r 0 2000 >/dev/null
"$V" -C "$T" block create blue b 0 1000 >/dev/null
"$V" -C "$T" block create song s 0 2000 >/dev/null
"$V" -C "$T" timeline append main r r >/dev/null
expect_code 0 "add a track" "$V" -C "$T" timeline track main add over --name Overlay
expect_code 0 "add a music track" "$V" -C "$T" timeline track main add music --name Music
expect_code 0 "move the music track to the bottom" "$V" -C "$T" timeline track main move music 3
check "track order is the priority" grep -q "^tracks=over,main,music$" "$T/timelines/main.ini"
expect_code 0 "place a clip on a track" "$V" -C "$T" timeline clip main add over b 1000
expect_code 0 "place the MP3 on the music track" "$V" -C "$T" timeline clip main add music s 2500
expect_code 1 "overlapping clips are refused" "$V" -C "$T" timeline clip main add over b 1500
expect_code 1 "the main track takes no free clips" "$V" -C "$T" timeline clip main add main b 0
check "timeline lasts to the end of the last clip" sh -c "'$V' -C '$T' timeline inspect main | grep -q '0:00:04.500'"
expect_code 0 "export a layered timeline" "$V" -C "$T" export main "$WORK/tracks.mp4" --width 320 --height 180
check "layered export length [$(format_duration "$WORK/tracks.mp4")]" near "$(format_duration "$WORK/tracks.mp4")" 4.5 0.05
L1=$(center_rgb "$WORK/tracks.mp4" 0.5); L2=$(center_rgb "$WORK/tracks.mp4" 1.5); L3=$(center_rgb "$WORK/tracks.mp4" 2.5); L4=$(center_rgb "$WORK/tracks.mp4" 4.2)
check "main track shows where nothing covers it [$L1]" sh -c "echo '$L1' | awk '{exit !(\$1 > 180 && \$3 < 80)}'"
check "a higher track covers the main track [$L2]" sh -c "echo '$L2' | awk '{exit !(\$3 > 180 && \$1 < 80)}'"
check "after the clip the main track shows again [$L3]" sh -c "echo '$L3' | awk '{exit !(\$1 > 180 && \$3 < 80)}'"
check "an audio-only track does not cover the picture; black after the main track [$L4]" sh -c "echo '$L4' | awk '{exit !(\$1 < 40 && \$2 < 40 && \$3 < 40)}'"
M_ON=$(max_volume "$WORK/tracks.mp4" 4.0 0.4)
check "the MP3 track is heard after the video ends [$M_ON dB]" near "$M_ON" -12 12
"$V" -C "$T" timeline track main set music muted true >/dev/null
expect_code 0 "export with the music muted" "$V" -C "$T" export main "$WORK/tracks muted.mp4" --width 320 --height 180
M_OFF=$(max_volume "$WORK/tracks muted.mp4" 4.0 0.4)
check "a muted track is not heard [$M_OFF dB]" sh -c "[ '$M_OFF' = '-inf' ] || awk 'BEGIN{exit !($M_OFF < -60)}'"
expect_code 1 "a track with clips is not removed without --force" "$V" -C "$T" timeline track main remove over
check "block delete --force also removes its clips" sh -c "'$V' -C '$T' block delete b --force >/dev/null && ! grep -q '=b@' '$T/timelines/main.ini'"
expect_code 0 "an empty track is removed" "$V" -C "$T" timeline track main remove over
check "a removed track leaves no section" sh -c "! grep -q 'track.over' '$T/timelines/main.ini' && grep -q '^tracks=main,music$' '$T/timelines/main.ini'"
expect_code 0 "layered project validates" "$V" -C "$T" project validate

echo "# clip fades, gain, trim and split"
F="$WORK/fades project"
SONG_SUM=$(cksum < "$FX/song.mp3")
"$V" project create "$F" >/dev/null
"$V" -C "$F" import "$FX/song.mp3" --id song >/dev/null
"$V" -C "$F" block create song s 0 2000 >/dev/null
"$V" -C "$F" timeline track main add music >/dev/null
"$V" -C "$F" timeline clip main add music s 0 >/dev/null
expect_code 0 "export an unfaded clip" "$V" -C "$F" export main "$WORK/fades plain.mp4" --width 320 --height 180
expect_code 0 "fade in a clip" "$V" -C "$F" timeline clip main set music 1 fade_in 1000
expect_code 0 "fade out a clip" "$V" -C "$F" timeline clip main set music 1 fade_out 500
expect_code 0 "clip gain" "$V" -C "$F" timeline clip main set music 1 gain 0.5
expect_code 1 "fades longer than the clip are refused" "$V" -C "$F" timeline clip main set music 1 fade_out 1500
expect_code 1 "a gain out of range is refused" "$V" -C "$F" timeline clip main set music 1 gain 9
check "the envelope is one line of text" grep -q "^0001=s@0 fade_in=1000 fade_out=500 gain=0.5$" "$F/timelines/main.ini"
expect_code 0 "export a faded clip" "$V" -C "$F" export main "$WORK/fades.mp4" --width 320 --height 180
P_MID=$(max_volume "$WORK/fades plain.mp4" 1.1 0.3); F_START=$(max_volume "$WORK/fades.mp4" 0.0 0.1)
F_MID=$(max_volume "$WORK/fades.mp4" 1.1 0.3); F_END=$(max_volume "$WORK/fades.mp4" 1.92 0.08)
check "fade in starts near silence [$F_START dB, full $F_MID dB]" awk "BEGIN{exit !($F_START < $F_MID - 12)}"
S_SRC=$(max_volume "$FX/song.mp3" 1.1 0.3)
check "a mono source plays at full level on both sides [$P_MID vs source $S_SRC dB]" near "$P_MID" "$S_SRC" 1
check "gain 0.5 is -6 dB [$F_MID vs $P_MID dB]" near "$F_MID" "$(awk "BEGIN{print $P_MID - 6.02}")" 1
check "fade out ends near silence [$F_END dB]" awk "BEGIN{exit !($F_END < $F_MID - 12)}"
check "the media file was not touched" test "$(cksum < "$FX/song.mp3")" = "$SONG_SUM"
expect_code 0 "split a clip" "$V" -C "$F" timeline clip main split music 1 800
check "split: fade in stays on the first part, fade out on the second" sh -c "grep -q '^0001=s@0 fade_in=800 gain=0.5$' '$F/timelines/main.ini' && grep -q '^0002=s_b@800 fade_out=500 gain=0.5$' '$F/timelines/main.ini'"
expect_code 0 "trim the start of a clip" "$V" -C "$F" timeline clip main trim music 2 1000 2000
check "trimming the start keeps the sound in place" grep -q "^0002=s_b@1000 fade_out=500 gain=0.5$" "$F/timelines/main.ini"
check "the trimmed clip's block changed (text only)" sh -c "grep -q '^start_ms=1000$' '$F/blocks/s_b.ini'"
"$V" -C "$F" timeline clip main add music s_b 3000 >/dev/null
expect_code 0 "trim one use of a shared block" "$V" -C "$F" timeline clip main trim music 3 1500 2000
check "a shared block is forked, other uses unchanged" sh -c "grep -q '^0002=s_b@1000 ' '$F/timelines/main.ini' && grep -q '^0003=s_b_t@3500$' '$F/timelines/main.ini' && grep -q '^start_ms=1000$' '$F/blocks/s_b.ini'"
expect_code 1 "trim that would overlap the previous clip is refused" "$V" -C "$F" timeline clip main trim music 2 0 2000
sed -i 's/^0003=s_b_t@3500$/0003=s_b_t@3500 wobble=3/' "$F/timelines/main.ini"
expect_code 3 "an unknown clip option makes the timeline unreadable (never dropped)" "$V" -C "$F" project validate
check "the unreadable timeline is left as it was" grep -q "wobble=3" "$F/timelines/main.ini"
sed -i 's/ wobble=3$//' "$F/timelines/main.ini"
expect_code 0 "faded project validates" "$V" -C "$F" project validate

echo "# sound-only export"
expect_code 0 "export a sound timeline to FLAC" "$V" -C "$F" export main "$WORK/fades.flac"
C_A=$(probe "$WORK/fades.flac" a:0 stream=codec_name); C_V=$(probe "$WORK/fades.flac" v stream=codec_name)
check "FLAC has sound and no picture [$C_A, picture '$C_V']" test "$C_A" = flac -a -z "$C_V"
check "FLAC lasts as the timeline [$(format_duration "$WORK/fades.flac")]" near "$(format_duration "$WORK/fades.flac")" 4.0 0.02
S_FADE=$(max_volume "$WORK/fades.flac" 0.0 0.1); S_MID=$(max_volume "$WORK/fades.flac" 0.5 0.2)
check "FLAC keeps the fade in [$S_FADE vs $S_MID dB]" awk "BEGIN{exit !($S_FADE < $S_MID - 12)}"
for ext in mp3 m4a opus wav; do
    expect_code 0 "export to .$ext" "$V" -C "$F" export main "$WORK/fades.$ext"
done
CODECS="$(probe "$WORK/fades.mp3" a:0 stream=codec_name) $(probe "$WORK/fades.m4a" a:0 stream=codec_name) $(probe "$WORK/fades.opus" a:0 stream=codec_name) $(probe "$WORK/fades.wav" a:0 stream=codec_name)"
check "mp3, m4a, opus, wav encoders [$CODECS]" test "$CODECS" = "mp3 aac opus pcm_s16le"
expect_code 0 "default output of a timeline without pictures" "$V" -C "$F" export main
check "is export/main.mp3" test -s "$F/export/main.mp3"
expect_code 0 "sound of a video timeline to WAV" "$V" -C "$T" export main "$WORK/tracks.wav"
check "WAV of the layered timeline lasts as the video [$(format_duration "$WORK/tracks.wav")]" near "$(format_duration "$WORK/tracks.wav")" 4.5 0.02
check "nothing left beside the sound exports" sh -c "! ls '$WORK' | grep -q '\.part'"

echo "# Audacity import"
if command -v python3 >/dev/null 2>&1; then
    python3 "$ROOT/tst/test_import_aup3.py" "$V" "$WORK" > "$WORK/aup3.log" 2>&1
    sed -n 's/^\(ok  \|FAIL\) /&/p' "$WORK/aup3.log" | while IFS= read -r line; do echo "$line"; done
    grep -q "^aup3 import: all passed" "$WORK/aup3.log" && ok "Audacity session import" || bad "Audacity session import (see $WORK/aup3.log)"
else
    echo "skip Audacity import: python3 not found"
fi

echo "# albums"
expect_code 0 "create an album" "$V" -C "$T" album create trip --name "Road trip"
expect_code 0 "add media to an album" "$V" -C "$T" album add trip song red blue
expect_code 1 "adding unknown media is refused" "$V" -C "$T" album add trip nothing
expect_code 0 "reorder an album" "$V" -C "$T" album move trip 3 1
check "album items in the new order" sh -c "grep -q '^0001=blue$' '$T/albums/trip.ini' && grep -q '^0002=song$' '$T/albums/trip.ini' && grep -q '^0003=red$' '$T/albums/trip.ini'"
expect_code 0 "a second album" "$V" -C "$T" album create chill
expect_code 0 "move the second album first" "$V" -C "$T" album position chill 1
check "albums listed in their order" sh -c "[ \"\$('$V' -C '$T' album list | awk '{print \$1}' | tr '\n' ' ')\" = 'chill trip ' ]"
expect_code 1 "media in an album cannot be removed" "$V" -C "$T" media remove blue
expect_code 0 "rename a media in an album" "$V" -C "$T" media rename song tune
check "albums follow a renamed media" grep -q "^0002=tune$" "$T/albums/trip.ini"
expect_code 0 "remove an album item" "$V" -C "$T" album remove trip 1
expect_code 0 "delete an album" "$V" -C "$T" album delete chill
check "deleting an album keeps its media" sh -c "test ! -e '$T/albums/chill.ini' && '$V' -C '$T' media list | grep -q '^tune '"
"$V" -C "$T" tag create chorus --name "Chorus" >/dev/null
"$V" -C "$T" block create tune hook 500 1500 --name "The hook" >/dev/null
expect_code 0 "tag a block" "$V" -C "$T" block tag hook chorus
check "block tag written in its INI" grep -q "^tags=chorus$" "$T/blocks/hook.ini"
check "block list filters by tag" sh -c "[ \"\$('$V' -C '$T' block list --tag chorus | awk '{print \$1}')\" = 'hook' ]"
expect_code 1 "tagging a block with an unknown tag is refused" "$V" -C "$T" block tag hook nope
check "split pieces keep the block's tags" sh -c "'$V' -C '$T' block split hook 1000 hook_a hook_b >/dev/null && grep -q '^tags=chorus$' '$T/blocks/hook_b.ini'"
expect_code 1 "a tag on a block is not deleted without --force" "$V" -C "$T" tag delete chorus
expect_code 0 "albums hold blocks" "$V" -C "$T" album add trip block:hook_a tune
check "block item written with its prefix" grep -q "=block:hook_a$" "$T/albums/trip.ini"
check "album show lists the block" sh -c "'$V' -C '$T' album show trip | grep -q 'block:hook_a'"
expect_code 1 "unknown block items are refused" "$V" -C "$T" album add trip block:nothing
expect_code 1 "a block in an album is not deleted without --force" "$V" -C "$T" block delete hook_a
check "block delete --force takes it out of albums" sh -c "'$V' -C '$T' block delete hook_a --force >/dev/null && ! grep -q 'block:hook_a' '$T/albums/trip.ini'"
expect_code 0 "tag delete --force untags blocks" "$V" -C "$T" tag delete chorus --force
check "the block lost the deleted tag" sh -c "! grep -q '^tags=' '$T/blocks/hook_b.ini'"
expect_code 0 "project with albums validates" "$V" -C "$T" project validate

echo "# cancellation"
"$V" timeline create long >/dev/null
for i in 1 2 3 4 5 6 7 8; do "$V" timeline append long intro scene01 scene02 >/dev/null; done
"$V" timeline set long preset veryslow >/dev/null
"$V" export long "$WORK/long.mp4" >/dev/null 2>&1 &
PID=$!
sleep 1
kill -INT "$PID"
wait "$PID"
CODE=$?
check "cancelled export exits 4 [$CODE]" test "$CODE" -eq 4
check "cancelled export leaves no output" test ! -e "$WORK/long.mp4" -a ! -e "$WORK/long.mp4.part"
"$V" export long "$WORK/orphan.mp4" >/dev/null 2>&1 &
PID=$!
sleep 1
kill -KILL "$PID"
wait "$PID" 2>/dev/null
sleep 0.5
orphans() { ps -C ffmpeg -o pid=,args= | grep -F "$WORK/orphan.mp4" | awk '{print $1}'; }
check "ffmpeg does not outlive a killed editor" test -z "$(orphans)"
for pid in $(orphans); do kill -KILL "$pid"; done
rm -f "$WORK/orphan.mp4" "$WORK/orphan.mp4.part"

echo "# project is plain text"
check "no binary files in project definitions" sh -c '! grep -rIL . project.ini media/*.ini blocks timelines | grep -q .'

cd "$ROOT" || exit 1
echo
echo "passed: $PASS  failed: $FAIL"
[ "$FAIL" -eq 0 ]
