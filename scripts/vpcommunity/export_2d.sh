#!/bin/bash
# Command line Export 2D (the same steps as the editor "Export 2D" menu).
# Usage: [STEP=...] [OUTPUT=folder] export_2d.sh table.vpx work_folder [Key=value ...]   (keys of [TableOverride])
# STEP: fondo (background), palette (flippers), luci (lights), pezzi (moving parts), palla (ball), tutti (all five,
# default) or esporta (check the asset register: if everything is up to date VPX writes the final folder
# <table>_2d next to the table, or OUTPUT; otherwise it lists the steps to redo).
VPX_DIR="${VPX_DIR:-$(cd "$(dirname "$0")" && pwd)}"
PROFILE="${PROFILE:-$VPX_DIR/export2d/cabinet.ini}"
TABLE="$(realpath "$1")"; OUT="$(realpath -m "$2")"; shift 2
mkdir -p "$OUT"
TINI="$OUT/view.ini"
{ echo "[TableOverride]"; for kv in "$@"; do echo "${kv%%=*} = ${kv#*=}"; done; } > "$TINI"
cd "$VPX_DIR"
VPX_EXPORT2D="$OUT" VPX_EXPORT2D_PASSO="${STEP:-tutti}" VPX_EXPORT2D_USCITA="${OUTPUT:-}" timeout 600 \
  ./VPinballX_BGFX -PrefPath "$VPX_DIR/export2d/" -Ini "$PROFILE" -TableIni "$TINI" -Play "$TABLE" > "$OUT/vpx.log" 2>&1
if [ "${STEP:-tutti}" = esporta ]; then
  # the "table weight" summary has the same text as the Pinball Editor 2D CHECK (details: peso.json in the final folder)
  grep -q "final 2D folder written" "$OUT/vpx.log" && { grep "final 2D folder" "$OUT/vpx.log"; grep -o "Peso del tavolo:.*" "$OUT/vpx.log"; exit 0; }
  echo "Not exported, see $OUT/vpx.log and $OUT/controllo.json"; exit 1
fi
grep -q "asset register updated" "$OUT/vpx.log" && echo "OK step ${STEP:-tutti}: $OUT" || { echo "ERROR: see $OUT/vpx.log"; exit 1; }
