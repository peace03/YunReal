#!/usr/bin/env bash
# v4: the fitted head with even open eyes, a level mouth, more skin relief and a fuller bob, beside v3p. Local only: needs <work>/photo_fit.npz
# (gnm_fit_photo.py) and AnyHair in <face_source>/anyhair/src. No render of it belongs in the repository.
# bash run_v4.sh <face_source> <work> <python with numpy, scipy, pillow>     GPU steps take the shared lock one by one.
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; mkdir -p "$W/v4f"
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 25 -- "$@"; }
get() { "$PY" -I -c 'import json,sys;print(json.dumps(json.load(open(sys.argv[1]))["faces"][sys.argv[2]].get(sys.argv[3],{})))' "$@"; }
[ -f "$W/ah/any_hair_core.dll" ] || "$PY" -I "$T/build_anyhair.py" "$SRC/anyhair/src" "$W/ah"
one() {  # <candidates json> <name>
  "$PY" -I "$T/identity.py" "$SRC" "$W" "$1"; "$PY" -I "$T/sculpt.py" "$SRC" "$W" "gnm_$2" "${2}_s" "$W/${2}_params.json"; "$PY" -I "$T/look2.py" "$W" "${2}_s" "${2}_bald" "$W/${2}_look.json"
  "$PY" -I "$T/hair_shell.py" "$W" "${2}_bald" "${2}_vol" "$(get "$1" "$2" hair)"; "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/hair_fuse.py" -- "$W" "${2}_bald" "${2}_vol" "${2}_shell" 0.95
  gpu "$PY" -I "$T/hair_grow.py" "$SRC/anyhair/src" "$W/ah/any_hair_core.dll" "$W" "${2}_bald" "${2}_shell" "${2}_hair" "$(get "$1" "$2" grow)"
  for o in '{"mode":"skin","size":[1600,2000],"samples":160,"grain":0.45,"views":["face"]}' '{"mode":"skin","size":[1200,1500],"samples":128,"grain":0.45,"views":["front","q45","side"]}'; do
    gpu "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/v4f" "${2}_hair" "$o"; done
}
one "$T/gnm_v3_candidates.json" v3p; one "$T/gnm_v4.json" v4
"$PY" -I "$T/sheet4.py" "$W/v4f" "$SRC/sheet_v4.jpg"
