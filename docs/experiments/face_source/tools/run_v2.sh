#!/usr/bin/env bash
# Old A and new A, baked maps, lash cards, parts, tile check and sheets. Run run.sh first (same arguments): it makes gnm_ea, gnm_bald and gnm_hair.
# bash run_v2.sh <face_source> <work> <python with numpy, scipy, pillow>     GPU steps take the shared lock one by one.
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd -W)"; SRC="$(cygpath -m "$1")"; W="$(cygpath -m "$2")"; PY="$3"; M="$SRC/v2_maps"; BL="C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"; mkdir -p "$M" "$W/v2"
[ -f "$W/a1_hair.npz" ] || cp "$W/gnm_hair.npz" "$W/a1_hair.npz"
"$PY" -I "$T/sculpt.py" "$SRC" "$W" gnm_ea f1_s "$T/gnm_v2_params.json"; "$PY" -I "$T/look2.py" "$W" f1_s f1_bald
"$PY" -I "$T/groom2.py" "$W" f1_bald f1_hair & g=$!; "$PY" -I "$T/maps.py" "$W" gnm_ea f1_bald "$M"; "$PY" -I "$T/lash_cards.py" "$W" f1_bald "$M"; wait $g
bl() { "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$@"; }
gpu() { "$PY" -I "$T/gpu_lock.py" --wait 20 -- "$BL" -b --factory-startup --disable-autoexec --python-exit-code 1 -P "$@"; }
bl "$T/parts.py" -- "$W" f1_bald "$M" "$SRC/v2_parts.glb"
gpu "$T/render.py" -- "$W" "$W/v2" a1_hair,f1_hair '{"mode":"skin","size":[1600,2000],"samples":160,"grain":0.45,"views":["face"]}'
gpu "$T/render.py" -- "$W" "$W/v2" a1_hair,f1_hair '{"mode":"skin","size":[1200,1500],"samples":128,"grain":0.45,"views":["front","q45","side"]}'
gpu "$T/bake.py" -- "$W" f1_bald "$M" 4096
gpu "$T/render.py" -- "$W" "$W/v2" f1_bald '{"mode":"skin","size":[1600,2000],"samples":128,"grain":0.45,"views":["face"],"tag":"_maps","maps":"'"$M"'","cards":"'"$M"'/lash_cards.png","base":"'"$W"'/f1_bald"}'
"$PY" -I "$T/tile_qa.py" "$W/v2/a1_hair_face.png" "$W/v2/f1_hair_face.png" "$W/tiles.png" "$T/../shots/face_source_v2_qa.json" 
"$PY" -I "$T/sheet2.py" "$W/v2" "$W/v2" "$W/tiles.png" "$M" "$T/../shots"
