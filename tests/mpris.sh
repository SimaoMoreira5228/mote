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

SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software "$app" \
    --data-dir "$directory" \
    --audio null \
    --add-folder "$fixtures" &
app_pid=$!

available=false
attempt=0
while [ "$attempt" -lt 50 ]; do
    if busctl --user status org.mpris.MediaPlayer2.mote >/dev/null 2>&1; then
        available=true
        break
    fi
    attempt=$((attempt + 1))
    sleep 0.1
done
if [ "$available" != "true" ]; then
    echo "MPRIS service did not appear" >&2
    exit 1
fi

introspection=$(busctl --user introspect org.mpris.MediaPlayer2.mote \
    /org/mpris/MediaPlayer2)
echo "$introspection" | grep -q 'PlayPause'
echo "$introspection" | grep -q 'Seek'
echo "$introspection" | grep -q 'CanQuit'

identity=$(busctl --user get-property org.mpris.MediaPlayer2.mote \
    /org/mpris/MediaPlayer2 org.mpris.MediaPlayer2 Identity)
echo "$identity" | grep -q 'Mote'

status=$(busctl --user get-property org.mpris.MediaPlayer2.mote \
    /org/mpris/MediaPlayer2 org.mpris.MediaPlayer2.Player PlaybackStatus)
echo "$status" | grep -q 'Stopped'

busctl --user call org.mpris.MediaPlayer2.mote /org/mpris/MediaPlayer2 \
    org.mpris.MediaPlayer2 Quit >/dev/null
wait "$app_pid"
app_pid=""
