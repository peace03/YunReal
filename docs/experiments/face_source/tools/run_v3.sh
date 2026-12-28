#!/usr/bin/env bash
# v3 candidates with AnyHair hair, beside v2. Run run.sh and run_v2.sh first (same arguments): they make f1_hair. AnyHair source in <face_source>/anyhair/src.
# A fitted head joins in only if <work>/photo_fit.npz exists (gnm_fit_photo.py; local, never committed).
# bash run_v3.sh <face_source> <work> <python with numpy, scipy, pillow> [pick, default v3a]
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; PICK="${4:-v3a}"; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; J="$T/gnm_v3_candidates.json"; mkdir -p "$W/v3"
bl() { "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$@"; }
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 25 -- "$@"; }
[ -f "$W/ah/any_hair_core.dll" ] || "$PY" -I "$T/build_anyhair.py" "$SRC/anyhair/src" "$W/ah"
"$PY" -I "$T/identity.py" "$SRC" "$W" "$J"; N="v3a v3b v3c v3d"; [ -f "$W/photo_fit.npz" ] && N="$N v3p"
one() {
  "$PY" -I "$T/sculpt.py" "$SRC" "$W" "gnm_$1" "${1}_s" "$W/${1}_params.json"; "$PY" -I "$T/look2.py" "$W" "${1}_s" "${1}_bald" "$W/${1}_look.json"
  "$PY" -I "$T/hair_shell.py" "$W" "${1}_bald" "${1}_vol" "$("$PY" -I -c 'import json,sys;print(json.dumps(json.load(open(sys.argv[1]))["faces"][sys.argv[2]].get("hair",{})))' "$J" "$1")"
  bl "$T/hair_fuse.py" -- "$W" "${1}_bald" "${1}_vol" "${1}_shell" 0.95
}
P=(); for c in $N; do one "$c" & P+=($!); done; for p in "${P[@]}"; do wait "$p"; done
L=f1_hair; for c in $N; do gpu "$PY" -I "$T/hair_grow.py" "$SRC/anyhair/src" "$W/ah/any_hair_core.dll" "$W" "${c}_bald" "${c}_shell" "${c}_hair"; L="$L,${c}_hair"; done
for n in ${L//,/ }; do
  gpu "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/v3" "$n" '{"mode":"skin","size":[1600,2000],"samples":160,"grain":0.45,"views":["face"]}'
  gpu "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/v3" "$n" '{"mode":"skin","size":[1200,1500],"samples":128,"grain":0.45,"views":["front","q45","side"]}'
done
"$PY" -I "$T/sheet3.py" "$W/v3" "$PICK" "$T/../shots"
if [ -f "$W/photo_fit.npz" ]; then mkdir -p "$W/local"; "$PY" -I "$T/sheet3.py" "$W/v3" "$PICK" "$W/local" local; fi  # not for the repository
