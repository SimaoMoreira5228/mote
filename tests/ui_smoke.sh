#!/bin/sh
set -eu

app="$1"
fixtures="$2"
seed_script="$3"
python="$4"
directory=$(mktemp -d)
app_pid=""

cleanup() {
    if [ -n "$app_pid" ]; then
        kill "$app_pid" 2>/dev/null || true
        wait "$app_pid" 2>/dev/null || true
    fi
    rm -rf "$directory"
}
trap cleanup EXIT

wait_for_window() {
    window=""
    attempt=0
    while [ "$attempt" -lt 100 ]; do
        window=$(xdotool search --name "Mote" 2>/dev/null | head -n 1 || true)
        if [ -n "$window" ]; then
            return 0
        fi
        attempt=$((attempt + 1))
        sleep 0.05
    done
    return 1
}

SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software "$app" \
    --data-dir "$directory" \
    --audio null \
    --no-mpris \
    --window-size 1280x720 \
    --add-folder "$fixtures" >/dev/null 2>&1 &
app_pid=$!
if ! wait_for_window; then
    echo "Mote window did not appear during initial scan" >&2
    exit 1
fi
sleep 0.5
if command -v xclip >/dev/null 2>&1; then
    pasted="$directory/pasted-downloads"
    printf '%s' "$pasted" | xclip -selection clipboard -loops 4
    xdotool mousemove --window "$window" 100 306
    xdotool click 1
    sleep 0.25
    xdotool mousemove --window "$window" 500 584
    xdotool click 1
    sleep 0.2
    xdotool key ctrl+v
    sleep 0.2
    xdotool key Return
    sleep 0.2
    stored=$("$python" - "$directory/library.db" <<'PY'
import sqlite3
import sys

connection = sqlite3.connect(sys.argv[1])
row = connection.execute("SELECT value FROM settings WHERE key = 'download_folder';").fetchone()
connection.close()
print(row[0] if row else "")
PY
)
    if [ "$stored" != "$pasted" ]; then
        echo "Settings paste test failed: expected '$pasted', got '$stored'" >&2
        exit 1
    fi
fi
kill "$app_pid"
wait "$app_pid" 2>/dev/null || true
app_pid=""

"$python" "$seed_script" "$directory/library.db"

SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software "$app" \
    --data-dir "$directory" \
    --audio null \
    --no-mpris \
    --window-size 1280x720 >/dev/null 2>&1 &
app_pid=$!
if ! wait_for_window; then
    echo "Mote window did not appear with populated state" >&2
    exit 1
fi

for index in 0 1 2 3 4 5 6; do
    y=$((90 + index * 36))
    xdotool mousemove --window "$window" 100 "$y"
    sleep 0.05
    xdotool click 1
    sleep 0.25
    if ! kill -0 "$app_pid" 2>/dev/null; then
        echo "Mote exited after navigation index $index" >&2
        wait "$app_pid" || true
        app_pid=""
        exit 1
    fi
done

cycle=0
while [ "$cycle" -lt 40 ]; do
    xdotool mousemove --window "$window" 100 126
    xdotool click 1
    sleep 0.02
    xdotool mousemove --window "$window" 100 306
    xdotool click 1
    sleep 0.06
    if ! kill -0 "$app_pid" 2>/dev/null; then
        echo "Mote exited during populated Settings cycle $cycle" >&2
        wait "$app_pid" || true
        app_pid=""
        exit 1
    fi
    cycle=$((cycle + 1))
done

xdotool mousemove --window "$window" 500 500
for _ in 1 2 3 4 5 6 7 8 9 10; do
    xdotool click 5
    sleep 0.05
done
sleep 0.5
if ! kill -0 "$app_pid" 2>/dev/null; then
    echo "Mote exited after scrolling populated Settings" >&2
    wait "$app_pid" || true
    app_pid=""
    exit 1
fi

kill "$app_pid"
wait "$app_pid" 2>/dev/null || true
app_pid=""
