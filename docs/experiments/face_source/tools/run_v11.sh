#!/usr/bin/env bash
# v11: mesh of v10 kept; inner corners of the eyes, roll under the eyes, bridge of the nose and lips: small volumes in sculpt.py (feat), make-up layers in makeup.py, a sheet that carries the white to the corner in shading3.py.
# Local only. Needs in <work> what run_v10.sh leaves there (gnm_v8.npz, gnm_v10.npz, v10_bald.npz, v10_s.npz, v9 cameras, views.json, mp_gnm.npz, v9_contours.json, errs.json, renders of v10 in f/).
# Settings are read from <face_source>/v11 and never committed: v11_params, v11_detail, v11_look, v11_mk, v11_hair, cam_big (front camera at scale 5).
# bash run_v11.sh <face_source> <work> <python with numpy, scipy, pillow, mediapipe>
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; V="$W/views.json"; mkdir -p "$W/f"
for k in v11_params v11_detail v11_look v11_mk v11_hair cam_big; do cp "$SRC/v11/$k.json" "$W/"; done; cp "$W/gnm_v10.npz" "$W/gnm_v11.npz"
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 60 -- "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/f" "$@"; }
bl() { "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/$1" -- "${@:2}"; }
# shape, make-up, hair
"$PY" -I "$T/sculpt.py" "$SRC" "$W" gnm_v11 v11_s "$W/v11_params.json"; "$PY" -I "$T/normal_detail.py" "$W" v11_s v11_d v9 "$V" "$W/v11_detail.json"; bl untangle.py "$SRC" "$W" gnm_v11 v11_d v11_u
"$PY" -I "$T/look2.py" "$W" v11_u v11_b "$W/v11_look.json"; "$PY" -I "$T/makeup.py" "$W" v11_b v11_bald "$W/v11_mk.json"; bl thickness.py "$W" v11_bald; "$PY" -I "$T/hair_layers.py" "$W" v11_bald v11_hair "$W/v11_hair.json"
# checks: outlines, crossing faces at rest and in four expressions
"$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" pose v11_hair "$V" "$W/mp_gnm.npz" 2650 0; "$PY" -I "$T/outline_eval.py" "$SRC" "$W" gnm_v8.npz "$V" "$W/v9_contours.json" "$W/outline11.json" - v10_bald=v10_hair v11_bald=v11_hair
"$PY" -I "$T/expr_test.py" "$SRC" "$W" v11_bald gnm_v11.npz x11; for x in blink pucker; do bl untangle.py "$SRC" "$W" gnm_v11 x11_$x x11_${x}c; done
bl mesh_check.py "$W" "$W/mesh_check11.json" mark v10_bald:v10_s v11_bald:v11_s x11_open:v11_s x11_smile:v11_s x11_blink:v11_s x11_blinkc:v11_s x11_pucker:v11_s x11_puckerc:v11_s
# matched views, landmarks, final pictures, sheets
gpu v11_hair "{\"mode\":\"skin\",\"samples\":64,\"grain\":0.3,\"views\":[\"cam:$W/cam_v11_hair_left.json\",\"cam:$W/cam_v11_hair_front.json\",\"cam:$W/cam_v11_hair_right.json\"]}"; "$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" measure v11_hair "$V" "$W/mp_gnm.npz" "$W/f"
gpu v10_hair,v11_hair "{\"mode\":\"skin\",\"samples\":96,\"grain\":0.3,\"views\":[\"cam:$W/cam_big.json\"]}"
for l in '' ',"light":"three","tag":"_3p"'; do
  gpu v11_hair "{\"mode\":\"skin\",\"size\":[1600,2000],\"samples\":160,\"grain\":0.45,\"views\":[\"face\"]$l}"; gpu v11_hair "{\"mode\":\"skin\",\"size\":[1200,1500],\"samples\":128,\"grain\":0.45,\"views\":[\"front\",\"q45\",\"side\"]$l}"; done
"$PY" -I -c 'import json,sys;w=sys.argv[1];e=json.load(open(w+"/errs.json"));e["v11"]=json.load(open(w+"/err_v11_hair.json"));json.dump(e,open(w+"/errs.json","w"))' "$W"
"$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v11.jpg" --heads v10,v11 --parts; "$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v11_overlay.jpg" "$V" "$W/errs.json" --heads v10,v11 --parts
