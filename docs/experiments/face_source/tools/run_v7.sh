#!/usr/bin/env bash
# v7: softer look, tapered hair ends, no ash brown top hair, no tuft over the ear. Same fitted head as v6.
# Local only. Needs in <work> what run_v6.sh leaves there (gnm_v6.npz, v6_hair.npz, views.json, landmarks, err_v6_hair.json and the renders in f/).
# Picture dependent settings are read from <face_source>/v7 and never committed: v7_params.json, v7_look.json, v7_hair.json.
# bash run_v7.sh <face_source> <work> <python with numpy, scipy, pillow, mediapipe> [focal px]
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; F=${4:-2650}; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; V="$W/views.json"; mkdir -p "$W/f"
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 60 -- "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/f" "$@"; }
cp "$SRC"/v7/v7_params.json "$SRC"/v7/v7_look.json "$SRC"/v7/v7_hair.json "$W/"; cp "$W/gnm_v6.npz" "$W/gnm_v7.npz"
"$PY" -I "$T/sculpt.py" "$SRC" "$W" gnm_v7 v7_s "$W/v7_params.json"; "$PY" -I "$T/look2.py" "$W" v7_s v7_bald "$W/v7_look.json"
"$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/thickness.py" -- "$W" v7_bald; "$PY" -I "$T/hair_layers.py" "$W" v7_bald v7_hair "$W/v7_hair.json"
"$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" pose v7_hair "$V" "$W/mp_gnm.npz" "$F" 0
gpu v7_hair "{\"mode\":\"skin\",\"samples\":64,\"grain\":0.3,\"views\":[\"cam:$W/cam_v7_hair_left.json\",\"cam:$W/cam_v7_hair_front.json\",\"cam:$W/cam_v7_hair_right.json\"]}"
"$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" measure v7_hair "$V" "$W/mp_gnm.npz" "$W/f"
for l in '' ',"light":"three","tag":"_3p"'; do
  gpu v7_hair "{\"mode\":\"skin\",\"size\":[1600,2000],\"samples\":160,\"grain\":0.45,\"views\":[\"face\"]$l}"; gpu v7_hair "{\"mode\":\"skin\",\"size\":[1200,1500],\"samples\":128,\"grain\":0.45,\"views\":[\"front\",\"q45\",\"side\"]$l}"; done
"$PY" -I -c 'import json,sys;w=sys.argv[1];json.dump({n:json.load(open("%s/err_%s_hair.json"%(w,n))) for n in ("v6","v7")},open(w+"/errs.json","w"))' "$W"
"$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v7.jpg" --heads v6,v7; "$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v7_overlay.jpg" "$V" "$W/errs.json" --heads v6,v7
