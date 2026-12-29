#!/usr/bin/env bash
# v8: make-up as separate layers, clearer eyes, hair that frames the cheeks, even ivory skin. Same fitted head as v6 and v7.
# Local only. Needs in <work> what run_v7.sh leaves there (gnm_v6.npz, v7_hair.npz, views.json, landmarks, err_v7_hair.json and the renders in f/).
# Picture dependent settings are read from <face_source>/v8 and never committed: v8_params.json, v8_look.json, v8_mk.json, v8_hair.json.
# bash run_v8.sh <face_source> <work> <python with numpy, scipy, pillow, mediapipe> [focal px]
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; F=${4:-2650}; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; V="$W/views.json"; mkdir -p "$W/f"
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 60 -- "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/f" "$@"; }
cp "$SRC"/v8/v8_params.json "$SRC"/v8/v8_mk.json "$SRC"/v8/v8_look.json "$SRC"/v8/v8_hair.json "$W/"; cp "$W/gnm_v6.npz" "$W/gnm_v8.npz"
"$PY" -I "$T/sculpt.py" "$SRC" "$W" gnm_v8 v8_s "$W/v8_params.json"; "$PY" -I "$T/look2.py" "$W" v8_s v8_b0 "$W/v8_look.json"; "$PY" -I "$T/makeup.py" "$W" v8_b0 v8_bald "$W/v8_mk.json"  # the head without make-up stays in v8_b0; render option "mk": 0..1 scales the make-up
"$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/thickness.py" -- "$W" v8_bald; "$PY" -I "$T/hair_layers.py" "$W" v8_bald v8_hair "$W/v8_hair.json"
"$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" pose v8_hair "$V" "$W/mp_gnm.npz" "$F" 0
gpu v8_hair "{\"mode\":\"skin\",\"samples\":64,\"grain\":0.3,\"views\":[\"cam:$W/cam_v8_hair_left.json\",\"cam:$W/cam_v8_hair_front.json\",\"cam:$W/cam_v8_hair_right.json\"]}"
"$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" measure v8_hair "$V" "$W/mp_gnm.npz" "$W/f"
for l in '' ',"light":"three","tag":"_3p"'; do
  gpu v8_hair "{\"mode\":\"skin\",\"size\":[1600,2000],\"samples\":160,\"grain\":0.45,\"views\":[\"face\"]$l}"; gpu v8_hair "{\"mode\":\"skin\",\"size\":[1200,1500],\"samples\":128,\"grain\":0.45,\"views\":[\"front\",\"q45\",\"side\"]$l}"; done
"$PY" -I -c 'import json,sys;w=sys.argv[1];json.dump({n:json.load(open("%s/err_%s_hair.json"%(w,n))) for n in ("v7","v8")},open(w+"/errs.json","w"))' "$W"
"$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v8.jpg" --heads v7,v8; "$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v8_overlay.jpg" "$V" "$W/errs.json" --heads v7,v8
