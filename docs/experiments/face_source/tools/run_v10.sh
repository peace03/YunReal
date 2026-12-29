#!/usr/bin/env bash
# v10: shape of v9 kept; torn eye corners of the control mesh mended, lid step without folding, leftovers relaxed; crown volume and layered ends, dewy zones, soft powdered brows.
# Local only. Needs in <work> what run_v9.sh leaves there (gnm_v8.npz, gnm_v9.npz, v9_bald.npz, v9_s.npz, nr_*, cam_/bias_ files, views.json, mp_gnm.npz, v9_contours.json, errs.json, renders of v9 in f/).
# Settings are read from <face_source>/v10 and never committed: v10_params, v10_detail, v10_look, v10_mk, v10_hair, corner.json.
# bash run_v10.sh <face_source> <work> <python with numpy, scipy, pillow, mediapipe>
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; V="$W/views.json"; mkdir -p "$W/f"
for k in v10_params v10_detail v10_look v10_mk v10_hair corner; do cp "$SRC/v10/$k.json" "$W/"; done
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 60 -- "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/f" "$@"; }
bl() { "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/$1" -- "${@:2}"; }
# mesh: mend, sculpt, fine relief, untangle
"$PY" -I "$T/gnm_mend.py" "$W" gnm_v8.npz gnm_v9.npz gnm_v10.npz
"$PY" -I "$T/sculpt.py" "$SRC" "$W" gnm_v10 v10_s "$W/v10_params.json"; "$PY" -I "$T/normal_detail.py" "$W" v10_s v10_d v9 "$V" "$W/v10_detail.json"; bl untangle.py "$SRC" "$W" gnm_v10 v10_d v10_u
# look, make-up, hair
"$PY" -I "$T/look2.py" "$W" v10_u v10_b "$W/v10_look.json"; "$PY" -I "$T/makeup.py" "$W" v10_b v10_bald "$W/v10_mk.json"; bl thickness.py "$W" v10_bald; "$PY" -I "$T/hair_layers.py" "$W" v10_bald v10_hair "$W/v10_hair.json"
# checks: outlines, crossing faces at rest and in four expressions; a closed eye gets a small corrective shape from the same tool
"$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" pose v10_hair "$V" "$W/mp_gnm.npz" 2650 0; "$PY" -I "$T/outline_eval.py" "$SRC" "$W" gnm_v8.npz "$V" "$W/v9_contours.json" "$W/outline10.json" - v9_bald=v9_hair v10_bald=v10_hair
"$PY" -I "$T/expr_test.py" "$SRC" "$W" v10_bald gnm_v10.npz x10; bl untangle.py "$SRC" "$W" gnm_v10 x10_blink x10_blinkc
bl mesh_check.py "$W" "$W/mesh_check.json" mark v9_bald:v9_s v10_bald:v10_s x10_open:v10_s x10_smile:v10_s x10_blink:v10_s x10_blinkc:v10_s x10_pucker:v10_s
B='"mode":"clay","size":[6000,7500],"samples":32,"views":["face"],"border":[0.225,0.576,0.425,0.684]'
gpu v9_bald_bad,v10_bald_bad "{$B,\"tag\":\"_clay\"}"; gpu v9_bald_bad,v10_bald_bad "{$B,\"wire\":1.1,\"tag\":\"_wire\"}"; for h in v9 v10; do for m in clay wire; do mv "$W/f/${h}_bald_bad_face_$m.png" "$W/f/${h}_bad_$m.png"; done; done
# matched views, landmarks, final pictures, sheets
gpu v10_hair "{\"mode\":\"skin\",\"samples\":64,\"grain\":0.3,\"views\":[\"cam:$W/cam_v10_hair_left.json\",\"cam:$W/cam_v10_hair_front.json\",\"cam:$W/cam_v10_hair_right.json\"]}"; "$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" measure v10_hair "$V" "$W/mp_gnm.npz" "$W/f"
for l in '' ',"light":"three","tag":"_3p"'; do
  gpu v10_hair "{\"mode\":\"skin\",\"size\":[1600,2000],\"samples\":160,\"grain\":0.45,\"views\":[\"face\"]$l}"; gpu v10_hair "{\"mode\":\"skin\",\"size\":[1200,1500],\"samples\":128,\"grain\":0.45,\"views\":[\"front\",\"q45\",\"side\"]$l}"; done
"$PY" -I -c 'import json,sys;w=sys.argv[1];e=json.load(open(w+"/errs.json"));e["v10"]=json.load(open(w+"/err_v10_hair.json"));json.dump(e,open(w+"/errs.json","w"))' "$W"
"$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v10.jpg" --heads v9,v10 --corner "$W/corner.json"; "$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v10_overlay.jpg" "$V" "$W/errs.json" --heads v9,v10
