#!/usr/bin/env bash
# v12..v16: repeat "look, change, measure again" with a fixed similarity score. Same mesh model as v11, new comb for the hair (outline filled), warmer looks, more make-up layers.
# Local only. Needs in <work> what run_v11.sh leaves there, plus dl/dino.onnx, dl/seg.tflite and face_landmarker.task (see LICENSES.md section 19). Settings and scores are read from <face_source>/<version> and never committed.
# bash run_loop.sh <face_source> <work> <python with numpy, scipy, opencv, mediapipe, onnxruntime, flip-evaluator> <version, e.g. v16>
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; H="$4"; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; V="$W/views.json"; mkdir -p "$W/f" "$W/maps"
for k in params look mk hair; do cp "$SRC/$H/${H}_$k.json" "$W/"; done; cp "$SRC/v16/"{rig_left,rig_front,rig_right,shell_raw}.json "$W/"; cp "$W/gnm_v11.npz" "$W/gnm_$H.npz"
"$PY" -I -c 'import json,sys;p=sys.argv[1];d=json.load(open(p));d["shell"]=sys.argv[2];json.dump(d,open(p,"w"))' "$W/${H}_hair.json" "$W/shell_raw.json"
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 60 -- "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/render.py" -- "$W" "$W/f" "$@"; }
bl() { "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$T/$1" -- "${@:2}"; }
"$PY" -I "$T/sculpt.py" "$SRC" "$W" "gnm_$H" "${H}_s" "$W/${H}_params.json"; "$PY" -I "$T/normal_detail.py" "$W" "${H}_s" "${H}_d" v9 "$V" "$W/v11_detail.json"; bl untangle.py "$SRC" "$W" "gnm_$H" "${H}_d" "${H}_u"
"$PY" -I "$T/look2.py" "$W" "${H}_u" "${H}_b" "$W/${H}_look.json"; "$PY" -I "$T/makeup.py" "$W" "${H}_b" "${H}_bald" "$W/${H}_mk.json"; bl thickness.py "$W" "${H}_bald"; "$PY" -I "$T/hair_layers.py" "$W" "${H}_bald" "${H}_hair" "$W/${H}_hair.json"
# mesh at rest and in four expressions, the sheet in the inner corner of the eyes included
"$PY" -I "$T/expr_test.py" "$SRC" "$W" "${H}_bald" "gnm_$H.npz" xp; for x in blink pucker; do bl untangle.py "$SRC" "$W" "gnm_$H" xp_$x xp_${x}c; done
bl mesh_check.py "$W" "$W/mesh_check_$H.json" "${H}_bald:${H}_s" xp_{open,smile,blink,blinkc,pucker,puckerc}":${H}_s"
# score: fixed cameras and lights, never touched between rounds
cd "$W"
gpu "${H}_hair" "{\"mode\":\"skin\",\"samples\":64,\"grain\":0.3,\"views\":[\"cam:$W/rig_left.json\",\"cam:$W/rig_front.json\",\"cam:$W/rig_right.json\"]}"
"$PY" -I "$T/similarity.py" score "$W" views.json "${H}_hair" "s_${H}_hair.json" maps
