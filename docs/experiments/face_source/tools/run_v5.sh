#!/usr/bin/env bash
# v5: likeness fit against one picture, layered hair, two lobe skin with zones and thickness, refracting eyes, three point light.
# Local only. Needs in <work>: photo_fit.npz (gnm_fit_photo.py), the files run_v4.sh leaves, and the picture dependent settings
# v5_params.json (sculpt), v5_look.json (look2), v5_hair.json (hair_layers), which are kept in <face_source>/v5 and never committed.
# bash run_v5.sh <face_source> <work> <python with numpy, scipy, pillow, mediapipe> <picture> <width> <height> [focal px]
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; PIC="$(cygpath -m "$4")"; X=$5; Y=$6; FL=${7:-0}; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; mkdir -p "$W/k" "$W/m" "$W/f"
bl() { local s=$1; shift; "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/$s" -- "$@"; }
al() { "$PY" -I -X utf8 "$T/gnm_align.py" "$W" "$SRC" "$@"; }
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 25 -- "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/f" "$@"; }
head_() { "$PY" -I "$T/gnm_refine.py" "$SRC" "$W" "$W/match.npz" "$W/mp_gnm.npz" gnm_v5 "$1" '{"sym":0.2,"sigma_mm":7,"cap_mm":4.5}'; "$PY" -I "$T/sculpt.py" "$SRC" "$W" gnm_v5 v5_s "$W/v5_params.json"; "$PY" -I "$T/look2.py" "$W" v5_s v5_bald "$W/v5_look.json"; }
cp "$SRC"/v5/v5_*.json "$W/"
# landmarks of the picture, and where MediaPipe's points sit on the GNM surface
al detect "$PIC" photo_mp.npy; al views; c=""; for k in 0 1 2 3 4 5 6 7 8 9; do c="$c,\"cam:$W/k$k.json\""; done
bl render.py "$W" "$W/k" v4_bald "{\"mode\":\"skin\",\"cpu\":1,\"fuzz\":0,\"samples\":10,\"views\":[${c:1}]}"; al map v4_bald "$W/k"
"$PY" -I "$T/gnm_match.py" "$SRC" "$W/photo_mp.npy" "$W/mp_gnm.npz" "$W/photo_fit.npz" "$X" "$Y" "$W/match.npz" "$FL"
F=$("$PY" -I -c 'import sys,numpy as np;print(float(np.load(sys.argv[1])["f"]))' "$W/match.npz")
# render, detect, move the surface, again
head_ -; al pose v5_bald photo_mp.npy camv5.json "$F" "$X" "$Y"; p=none
for i in 1 2 3; do bl render.py "$W" "$W/m" v5_bald "{\"mode\":\"skin\",\"cpu\":1,\"fuzz\":0,\"samples\":14,\"views\":[\"cam:$W/camv5.json\"]}"; al loop v5_bald photo_mp.npy camv5.json m/v5_bald_camv5.png "$p" y$i.npz; p=y$i.npz; head_ "$W/$p"; al pose v5_bald photo_mp.npy camv5.json "$F" "$X" "$Y" y${i}_bias.npy; done
bl thickness.py "$W" v5_bald; "$PY" -I "$T/hair_layers.py" "$W" v5_bald v5_hair "$W/v5_hair.json"
al pose v4_bald photo_mp.npy camv4.json "$F" "$X" "$Y"; for n in v4 v5; do "$PY" -I -c 'import json,sys;c=json.load(open(sys.argv[1]));c["scale"]=2;json.dump(c,open(sys.argv[2],"w"))' "$W/cam$n.json" "$W/cam${n}x.json"; done
for n in v4 v5; do
  for l in '' ',"light":"three","tag":"_3p"'; do
    gpu ${n}_hair "{\"mode\":\"skin\",\"size\":[1600,2000],\"samples\":160,\"grain\":0.45,\"views\":[\"face\"]$l}"; gpu ${n}_hair "{\"mode\":\"skin\",\"size\":[1200,1500],\"samples\":128,\"grain\":0.45,\"views\":[\"front\",\"q45\",\"side\"]$l}"; done
  gpu ${n}_hair "{\"mode\":\"skin\",\"samples\":96,\"grain\":0.3,\"gaze\":\"camera\",\"views\":[\"cam:$W/cam${n}x.json\"]}"; done
"$PY" -I "$T/sheet5.py" "$W/f" "$SRC/sheet_v5.jpg"
