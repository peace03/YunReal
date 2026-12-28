#!/usr/bin/env bash
# Rebuilds every head, render and the sheet. bash run.sh <face_source> <work> <python with numpy, scipy, pillow>
# <face_source> holds the downloads listed in LICENSES.md; <work> is a scratch folder. No window is opened.
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; R="$T/../../../.."; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"
BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"
mkdir -p "$W"
powershell -NoProfile -ExecutionPolicy Bypass -File "$T/build_j4b.ps1" -Work "$(cygpath -w "$W")" > "$W/build.log"
"$PY" -I "$T/glb_raw.py" "$R/samples/skyline42/characters/skyline_android.glb" "$W/src.bin"
"$W/dump_j4b.exe" "$W/src.bin" "$R/samples/skyline42/face/ea_youth_natural.face.json" "$W/j4b.bin"
"$PY" -I "$T/heads.py" "$SRC" "$W"
one() { "$PY" -I "$T/sculpt.py" "$SRC" "$W" "$2" "$1_bald" ${3:+"$3"} && "$PY" -I "$T/groom.py" "$W" "$1_bald" "$1_hair"; }
pids=(); one j4b j4b & pids+=($!); one gnm gnm_ea "$T/gnm_params.json" & pids+=($!); one ict ict_ea & pids+=($!); one mpfb mpfb_ea2 & pids+=($!)
for p in "${pids[@]}"; do wait "$p"; done
ren() { "$PY" -I "$T/gpu_lock.py" --wait 9 -- "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/final" "$1" "$2" > "$W/render_$3.log" 2>&1; }
ren j4b_bald,gnm_bald,ict_bald,mpfb_bald '{"mode":"skin","size":[800,1000],"samples":128,"views":["front","q45","side"]}' bald
ren j4b_hair,gnm_hair,ict_hair,mpfb_hair '{"mode":"skin","size":[800,1000],"samples":128,"views":["front","q45","side","face"]}' hair
ren j4b_bald,gnm_bald,ict_bald,mpfb_bald '{"mode":"skin","size":[1000,500],"samples":128,"views":["eye"]}' eye
"$PY" -I "$T/sheet.py" "$W/final" "$T/../shots"
