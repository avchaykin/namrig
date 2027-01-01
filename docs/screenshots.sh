#!/bin/bash
# Draws the pictures of the manual with simulated audio devices.
#   docs/screenshots.sh <NamRig program> <folder with captures>
set -euo pipefail
APP="$1"; CAPTURES="$2"; OUT="$(cd "$(dirname "$0")" && pwd)/images"
TEMP="$(mktemp -d)"
trap 'rm -rf "$TEMP"' EXIT
shot() {
    local name="$1"; shift
    mkdir -p "$TEMP/$name"
    printf '<?xml version="1.0" encoding="UTF-8"?>\n<PROPERTIES><VALUE name="folders" val="%s"/></PROPERTIES>\n' "$CAPTURES" > "$TEMP/$name/NamRig.settings"
    "$APP" --data "$TEMP/$name" --snapshot "$OUT/$name.png" "$@"
}
shot one-amp   --size 1200x440 &
shot two-amps  --size 1360x500 --parallel &
shot left-right --size 1360x500 --stereo --bent &
shot pedalboard --size 1360x420 --board &
shot switches  --size 1360x500 --switch --bent &
shot compact   --size 1200x440 --switch --small --light &
shot circles   --size 1360x500 --parallel --circles &
shot bold      --size 1360x420 --board --bold &
for scheme in monokai twilight dracula "monokai light" "dracula light" "gruvbox light" synthwave sunset neon "cyberpunk light"; do
    shot "${scheme/ /-}" --size 1360x500 --parallel --scheme "$scheme" &
done
shot node      --size 1360x560 --node &
shot midi      --size 1560x620 --midi &
shot recorder  --size 1360x520 --recorder &
shot looper    --size 1360x860 --looper &
shot spectrum  --size 1560x620 --spectrum --scheme monokai --colours 2 &
shot ridges    --size 1560x620 --spectrum --ridges &
shot settings  --size 1100x640 --settings &
wait
