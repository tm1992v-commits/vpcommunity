#!/bin/bash
# Starts the VPX LiveEdit editor (preview, declared unstable by the VPX authors) with the VPCommunity Export 2D menu.
# Usage: editor.sh [table.vpx]      (run from the program folder, or set VPX_DIR)
# Safety copies: before opening and every 3 minutes, if the table changed, in <table folder>/backups/ (last 30).
VPX_DIR="${VPX_DIR:-$(cd "$(dirname "$0")" && pwd)}"
TABLE="$1"
backup() {
  [ -f "$TABLE" ] || return
  local dir="$(dirname "$TABLE")/backups" name="$(basename "$TABLE" .vpx)"
  mkdir -p "$dir"
  local last="$(ls -t "$dir/$name"_*.vpx 2>/dev/null | head -1)"
  if [ -z "$last" ] || ! cmp -s "$TABLE" "$last"; then
    cp "$TABLE" "$dir/${name}_$(date +%Y%m%d_%H%M%S).vpx"
    ls -t "$dir/$name"_*.vpx | tail -n +31 | while read -r f; do rm -f "$f"; done
  fi
}
backup
( while sleep 180; do backup; done ) & GUARD=$!
cd "$VPX_DIR"
if [ -n "$TABLE" ]; then ./VPinballX_BGFX -LiveEdit "$(realpath "$TABLE")"; else ./VPinballX_BGFX -LiveEdit; fi
kill $GUARD 2>/dev/null; backup
