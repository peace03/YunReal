#!/usr/bin/env bash
# v6: one head for a neutral front and both sides, hair tucked behind the ears, light from behind split between skin and hair.
# Local only. Needs in <work>: v5_bald.npz and v5_hair.npz (run_v5.sh). Picture dependent files are read from
# <face_source>/v6 and never committed: views.json with its panels and landmarks (@W@ in it stands for <work>), v6_params.json, v6_look.json, v6_hair.json.
# bash run_v6.sh <face_source> <work> <python with numpy, scipy, pillow, mediapipe> [focal px] [outer eye corner distance mm]
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; F=${4:-2650}; EC=${5:-91}; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; V="$W/views.json"; mkdir -p "$W/f"
bl() { local s=$1; shift; "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/$s" -- "$@"; }
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 60 -- "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/f" "$@"; }
cams() { echo "\"cam:$W/cam_$1_left.json\",\"cam:$W/cam_$1_front.json\",\"cam:$W/cam_$1_right.json\""; }
measure() { "$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" pose "$1" "$V" "$W/mp_gnm.npz" "$F" 0; gpu "$1" "{\"mode\":\"skin\",\"samples\":64,\"grain\":0.3,\"views\":[$(cams "$1")]}"; "$PY" -I "$T/gnm_mv_eval.py" "$W" "$SRC" measure "$1" "$V" "$W/mp_gnm.npz" "$W/f"; }
cp "$SRC"/v6/*.json "$SRC"/v6/p?.* "$SRC"/v6/b0_*.npy "$SRC"/v6/mp_gnm.npz "$W/"
sed -i "s#@W@#$W#g" "$V"
# how badly the panels agree: solve without some of them, look at the ones left out
for u in '"front"' '"left","right"'; do "$PY" -I "$T/gnm_multiview.py" "$SRC" "$W" "$V" "$W/mp_gnm.npz" "$W/check.npz" "{\"use\":[$u]}"; done
"$PY" -I "$T/gnm_multiview.py" "$SRC" "$W" "$V" "$W/mp_gnm.npz" "$W/mv.npz"
"$PY" -I "$T/gnm_mv_head.py" "$SRC" "$W" "$W/mv.npz" v6 "$EC"; [ -f "$W/gnm_v5.npz" ] || cp "$W/gnm_v6.npz" "$W/gnm_v5.npz"  # only the vertex list is read, it is the same for both
"$PY" -I "$T/sculpt.py" "$SRC" "$W" gnm_v6 v6_s "$W/v6_params.json"; "$PY" -I "$T/look2.py" "$W" v6_s v6_bald "$W/v6_look.json"
bl thickness.py "$W" v6_bald; "$PY" -I "$T/hair_layers.py" "$W" v6_bald v6_hair "$W/v6_hair.json"
measure v5_hair; measure v6_hair  # with hair and with the same steps for both: the detector is unsteady on a bald side view
for n in v5 v6; do
  for l in '' ',"light":"three","tag":"_3p"'; do
    gpu ${n}_hair "{\"mode\":\"skin\",\"size\":[1600,2000],\"samples\":160,\"grain\":0.45,\"views\":[\"face\"]$l}"; gpu ${n}_hair "{\"mode\":\"skin\",\"size\":[1200,1500],\"samples\":128,\"grain\":0.45,\"views\":[\"front\",\"q45\",\"side\"]$l}"; done; done
"$PY" -I -c 'import json,sys;w=sys.argv[1];json.dump({n:json.load(open("%s/err_%s_hair.json"%(w,n))) for n in ("v5","v6")},open(w+"/errs.json","w"))' "$W"
"$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v6.jpg"; "$PY" -I "$T/sheet6.py" "$W/f" "$SRC/sheet_v6_overlay.jpg" "$V" "$W/errs.json"
