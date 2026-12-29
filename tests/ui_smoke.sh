#!/bin/sh
set -eu

app="$1"
fixtures="$2"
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

SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software "$app" \
    --data-dir "$directory" \
    --audio null \
    --no-mpris \
    --window-size 1280x720 \
    --add-folder "$fixtures" >/dev/null 2>&1 &
app_pid=$!

window=""
attempt=0
while [ "$attempt" -lt 100 ]; do
    window=$(xdotool search --name "Mote" 2>/dev/null | head -n 1 || true)
    if [ -n "$window" ]; then
        break
    fi
    attempt=$((attempt + 1))
    sleep 0.05
done
if [ -z "$window" ]; then
    echo "Mote window did not appear" >&2
    exit 1
fi

for index in 0 1 2 3 4 5 6; do
    y=$((90 + index * 36))
    xdotool mousemove --window "$window" 100 "$y"
    sleep 0.05
    xdotool click 1
    sleep 0.2
    if ! kill -0 "$app_pid" 2>/dev/null; then
        echo "Mote exited after navigation index $index" >&2
        wait "$app_pid" || true
        app_pid=""
        exit 1
    fi
done

kill "$app_pid"
wait "$app_pid" 2>/dev/null || true
app_pid=""
