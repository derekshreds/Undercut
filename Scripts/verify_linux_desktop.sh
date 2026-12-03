#!/bin/sh
# Run under Xvfb with xdotool and xwininfo on the installed app's architecture.
set -eu
stage=$1
scratch=$(mktemp -d)
pid=
cleanup() {
    if [ -n "$pid" ]; then
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
    rm -rf "$scratch"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$scratch/config"
export XDG_CACHE_HOME="$scratch/cache"
export XDG_DATA_HOME="$scratch/data"
export XDG_STATE_HOME="$scratch/state"
mkdir -p "$XDG_CONFIG_HOME" "$XDG_CACHE_HOME" "$XDG_DATA_HOME" "$XDG_STATE_HOME"

archive="$stage/Example Projects/Tread Signal.undercutpack"
sha256sum "$archive" > "$scratch/archive.sha256"
"$stage/Tools/Undercut Unpack" extract "$archive" "$scratch/Editable"
manifest=$(find "$scratch/Editable" -maxdepth 1 -name '*.undercut' -type f -print)
test -f "$manifest"
cp "$manifest" "$scratch/original-session.json"
touch -t 202001010000 "$manifest"
original_mtime=$(stat -c %Y "$manifest")
"$stage/Undercut" "$manifest" > "$scratch/app.log" 2>&1 &
pid=$!
if ! timeout 50 xdotool search --sync --onlyvisible --pid "$pid" --name "Undercut" > "$scratch/windows"; then
    cat "$scratch/app.log"
    xwininfo -root -tree
    exit 1
fi
main=$(head -n 1 "$scratch/windows")
xdotool getwindowname "$main"
timeout 8 xdotool windowfocus --sync "$main"
geometry=$(xdotool getwindowgeometry --shell "$main")
width=$(printf '%s\n' "$geometry" | awk -F= '$1 == "WIDTH" && $2 ~ /^[0-9]+$/ { print $2 }')
height=$(printf '%s\n' "$geometry" | awk -F= '$1 == "HEIGHT" && $2 ~ /^[0-9]+$/ { print $2 }')
test "$width" -gt 0 && test "$height" -gt 0
# Give the arranger keyboard focus inside the native JUCE window before Save.
xdotool mousemove --window "$main" "$((width * 2 / 3))" "$((height / 3))" click 1
sleep 1
xdotool key --clearmodifiers ctrl+s
for attempt in $(seq 1 25); do
    if [ "$(stat -c %Y "$manifest")" != "$original_mtime" ]; then
        break
    fi
    sleep 1
done
if [ "$(stat -c %Y "$manifest")" = "$original_mtime" ]; then
    cat "$scratch/app.log"
    exit 1
fi
python3 - "$scratch/original-session.json" "$manifest" <<'PY'
import json
from pathlib import Path
import sys

before, after = (json.loads(Path(arg).read_text()) for arg in sys.argv[1:])
assert after["name"] == before["name"] == "Tread Signal", after["name"]
assert [track["name"] for track in after["tracks"]] == [track["name"] for track in before["tracks"]]
print(f'Saved {after["name"]} with {len(after["tracks"])} original tracks using the installed window.')
PY
sha256sum --check "$scratch/archive.sha256"
kill -0 "$pid"
printf '%s\n' 'PASS installed Undercut opened and saved an editable project through its Linux window'
