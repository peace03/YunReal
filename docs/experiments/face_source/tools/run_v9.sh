#!/usr/bin/env bash
# v9: every skin vertex moves freely (no identity basis) until outlines, normals and landmarks of the three pictures agree; then a fine relief; make-up, skin and hair as in v8.
# Local only. Needs in <work> what run_v8.sh leaves there (gnm_v8.npz, v8_hair.npz, cam_/bias_ files of v8_hair, views.json, mp_gnm.npz, err_v8_hair.json, renders in f/) and ref_<view>.png, the three pictures.
# Picture dependent settings are read from <face_source>/v9 and never committed: v9_marks.json (hand marked outlines), s0_params/s0_look (start shape), v9_fit, v9_detail, v9_params, v9_look, v9_mk, v9_hair.json, v9_crops.txt.
# bash run_v9.sh <face_source> <work> <python with numpy, scipy, pillow, mediapipe, onnxruntime> <DAViD normal model .onnx>
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; NET="$4"; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; V="$W/views.json"; mkdir -p "$W/f" "$W/ol";
for k in v9_marks s0_params s0_look v9_fit v9_detail v9_params v9_look v9_mk v9_hair; do cp "$SRC/v9/$k.json" "$W/"; done
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 60 -- "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/f" "$@"; }
# targets: normals of the pictures, outlines snapped to their edges
while read -r view crops; do "$PY" -I "$T/normals_david.py" "$NET" "$W/ref_$view.png" "$W/nr_$view.npy" $crops; done < "$SRC/v9/v9_crops.txt"
"$PY" -I "$T/contour_snap.py" "$W" v9_marks.json "$W/v9_contours.json" "$W/snap.png"
# start: the v8 head without its hand made relief; solve; sculpt; fine relief
"$PY" -I "$T/sculpt.py" "$SRC" "$W" gnm_v8 s0_s "$W/s0_params.json"; "$PY" -I "$T/look2.py" "$W" s0_s s0 "$W/s0_look.json"
"$PY" -I "$T/gnm_vertex_fit.py" "$SRC" "$W" s0.npz gnm_v8.npz v8_hair "$V" "$W/mp_gnm.npz" "$W/v9_contours.json" gnm_v9.npz "$W/v9_fit.json"; "$PY" -I "$T/view_conflict.py" "$SRC" "$W" gnm_v8.npz v9 "$W/v9_contours.json"
"$PY" -I "$T/sculpt.py" "$SRC" "$W" gnm_v9 v9_s "$W/v9_params.json"; "$PY" -I "$T/normal_detail.py" "$W" v9_s v9_d v9 "$V" "$W/v9_detail.json"; "$PY" -I "$T/look2.py" "$W" v9_d v9_b "$W/v9_look.json"
# checks and clay before any skin
"$PY" -I "$T/makeup.py" "$W" v9_b v9_bald "$W/v9_mk.json"; "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/thickness.py" -- "$W" v9_bald; "$PY" -I "$T/hair_layers.py" "$W" v9_bald v9_hair "$W/v9_hair.json"; "$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" pose v9_hair "$V" "$W/mp_gnm.npz" 2650 0
"$PY" -I "$T/outline_eval.py" "$SRC" "$W" gnm_v8.npz "$V" "$W/v9_contours.json" "$W/outline.json" "$W/ol" v8_bald=v8_hair v9_bald=v9_hair
"$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/mesh_check.py" -- "$W" "$W/mesh_check.json" v8_bald:v8_s v9_bald:v9_s
"$PY" -I "$T/expr_test.py" "$SRC" "$W" v9_bald gnm_v9.npz x9; gpu x9_open,x9_smile,x9_blink,x9_pucker '{"mode":"clay","size":[480,600],"samples":24,"views":["face","q45"]}'
gpu v8_bald,v9_bald '{"mode":"clay","size":[960,1200],"samples":64,"views":["face","q45","sideL","side"]}'
for h in v8 v9; do gpu ${h}_bald "{\"mode\":\"clay\",\"samples\":48,\"views\":[\"cam:$W/cam_${h}_bald_o_left.json\",\"cam:$W/cam_${h}_bald_o_front.json\",\"cam:$W/cam_${h}_bald_o_right.json\"]}"; done
"$PY" -I "$T/sheet7.py" clay "$W/f" "$SRC/sheet_v9_clay.jpg" v8_bald v9_bald "$SRC/v9/v9_checks.json"; "$PY" -I "$T/sheet7.py" overlay "$W/f" "$SRC/sheet_v9_clay_overlay.jpg" v8_bald v9_bald "$W/outline.json" "$W/ol" "$V"
# skin, make-up and hair
gpu v9_hair "{\"mode\":\"skin\",\"samples\":64,\"grain\":0.3,\"views\":[\"cam:$W/cam_v9_hair_left.json\",\"cam:$W/cam_v9_hair_front.json\",\"cam:$W/cam_v9_hair_right.json\"]}"; "$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" measure v9_hair "$V" "$W/mp_gnm.npz" "$W/f"
for l in '' ',"light":"three","tag":"_3p"'; do
  gpu v9_hair "{\"mode\":\"skin\",\"size\":[1600,2000],\"samples\":160,\"grain\":0.45,\"views\":[\"face\"]$l}"; gpu v9_hair "{\"mode\":\"skin\",\"size\":[1200,1500],\"samples\":128,\"grain\":0.45,\"views\":[\"front\",\"q45\",\"side\"]$l}"; done
"$PY" -I -c 'import json,sys;w=sys.argv[1];json.dump({n:json.load(open("%s/err_%s_hair.json"%(w,n))) for n in ("v8","v9")},open(w+"/errs.json","w"))' "$W"
"$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v9.jpg" --heads v8,v9; "$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v9_overlay.jpg" "$V" "$W/errs.json" --heads v8,v9
