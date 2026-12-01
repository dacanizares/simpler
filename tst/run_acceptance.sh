#!/bin/sh
# Final acceptance scenario of the multi-player workspace (docs/testing.md). Needs a display and
# the test project from `make test`. Steps 1-23 and 24-25 run in two GUI sessions that check
# themselves; step 26 exports with the CLI. Media files must not change.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
V="$ROOT/bin/video"
WORK="$ROOT/tst/work"
P="$WORK/my video's [project]"
REPORT="$WORK/acceptance.txt"
[ -d "$P" ] || { echo "run 'make test' first (it creates the test project)"; exit 2; }

media_sums() { find "$WORK/fixtures dir" "$P/media" -type f ! -name '*.ini' -exec md5sum {} + | sort; }
rm -f "$REPORT" "$REPORT.expect" "$WORK/acceptance.mp4"
rm -rf "$P/workspace"
BEFORE=$(media_sums)

VIDEO_PASSKEY=123 VIDEO_GUI_ACCEPTANCE=1 VIDEO_GUI_REPORT="$REPORT" "$V" gui "$P" 2>/dev/null
VIDEO_PASSKEY=123 VIDEO_GUI_ACCEPTANCE=2 VIDEO_GUI_REPORT="$REPORT" "$V" gui "$P" 2>/dev/null

# 26. Export the edited timeline
EXPECTED=$("$V" -C "$P" timeline inspect main | sed -n '1s/.*, //p' | awk -F: '{ print $1 * 3600 + $2 * 60 + $3 }')
if "$V" -C "$P" export main "$WORK/acceptance.mp4" >/dev/null 2>&1; then
    GOT=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$WORK/acceptance.mp4")
    if awk "BEGIN { d = $GOT - $EXPECTED; exit !(d < 0.05 && d > -0.05) }"; then
        echo "ok   26 edited timeline exported [$GOT s, timeline $EXPECTED s]" >> "$REPORT"
    else
        echo "FAIL 26 edited timeline exported [$GOT s, timeline $EXPECTED s]" >> "$REPORT"
    fi
else
    echo "FAIL 26 edited timeline exported [export failed]" >> "$REPORT"
fi
if [ "$(media_sums)" = "$BEFORE" ]; then echo "ok   original media files unchanged" >> "$REPORT"
else                                       echo "FAIL original media files changed" >> "$REPORT"; fi

cat "$REPORT"
FAILED=$(grep -c '^FAIL' "$REPORT")
PASSED=$(grep -c '^ok' "$REPORT")
echo
echo "passed: $PASSED  failed: $FAILED"
[ "$FAILED" -eq 0 ]
