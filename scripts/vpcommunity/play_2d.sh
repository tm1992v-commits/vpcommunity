#!/bin/bash
# Plays a 2D exported table (folder <table>_2d next to the .vpx) with the lightweight 2D drawing (Play2DMode = 2).
# Physics and script are the normal VPX ones. Usage: play_2d.sh table.vpx [--fullscreen]
VPX_DIR="${VPX_DIR:-$(cd "$(dirname "$0")" && pwd)}"
TABLE="$(realpath "${1:?table.vpx}")"
[ -d "${TABLE%.vpx}_2d" ] || { echo "Missing ${TABLE%.vpx}_2d (run Export 2D first)"; exit 1; }
INI="$(mktemp --suffix=.ini)"
printf '[Player]\nPlay2DMode = 2\nShowFPS = 1\n' > "$INI"
[ "$2" = "--fullscreen" ] && printf 'PlayfieldFullScreen = 1\n' >> "$INI"
cd "$VPX_DIR"
./VPinballX_BGFX -PrefPath "$VPX_DIR/export2d/" -Ini "$VPX_DIR/export2d/play_pc.ini" -TableIni "$INI" -Play "$TABLE"
rm -f "$INI"
