"""Phase H-a: assemble one scene from live Poly Haven CC0 assets through MCP, capture before / after,
profile it and save it. Needs the network and a release player.

  . ./scripts/vulkan_env.ps1
  python -P docs/experiments/phase_h_a/tools/ha_assemble.py
"""
import argparse
import json
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(ROOT, "..", "..", ".."))
sys.path.append(os.path.join(REPO, "scripts"))
from quality_gate import Session, entities, to_patch  # noqa: E402

ASSETS = [
    {"id": "rogland_overcast", "resolution": "2k"},
    {"id": "forrest_ground_01", "resolution": "2k", "size_m": 120, "entity_id": "ph_ground"},
    {"id": "rock_moss_set_01", "resolution": "2k", "entity_id": "ph_rocks", "position": [-0.5, 0.0, -7.0]},
    {"id": "tree_stump_01", "resolution": "2k", "entity_id": "ph_stump", "position": [1.3, 0.0, 1.0], "yaw_deg": 30},
    {"id": "boulder_01", "resolution": "2k", "entity_id": "ph_boulder", "position": [-1.5, 0.0, 0.2], "yaw_deg": 60},
]


def capture(session, out, name):
    session.call("render.capture_aov", {"width": 1920, "height": 1080, "aovs": ["lit"], "output_dir": out, "frames": 48})
    png = next(f for f in os.listdir(out) if f.lower().endswith(".png") and "lit" in f.lower() and not f.startswith("ha_"))
    target = os.path.join(out, name)
    os.replace(os.path.join(out, png), target)
    print("captured", target)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.path.join(REPO, "build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe"))
    ap.add_argument("--out", default=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_h_shots"))
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    scene_dir = os.path.join(ROOT, "scene")
    shutil.rmtree(os.path.join(scene_dir, "polyhaven"), ignore_errors=True)
    before = os.path.join(scene_dir, "ha_before.yun.scene.json")
    after = os.path.join(scene_dir, "ha_after.yun.scene.json")

    s = Session(args.exe, before, os.path.join(ROOT, "out", "ha_assemble.log"))
    result = {"assets": []}
    try:
        capture(s, args.out, "ha_before_1080p.png")
        print(json.dumps(s.call("asset.search_polyhaven", {"type": "models", "query": "mossy rock", "limit": 3})))
        for a in ASSETS:
            r = s.call("asset.fetch_polyhaven", a)
            result["assets"].append(r)
            print(json.dumps({k: r.get(k) for k in ("id", "type", "bytes", "downloaded", "triangles", "placed", "warnings")}))
        # The same HDRI family as EXR: converted to .hdr in the cache (not placed).
        exr = s.call("asset.fetch_polyhaven", {"id": "overcast_soil_puresky", "resolution": "1k",
                                              "hdri_format": "exr", "place": False})
        print(json.dumps({k: exr.get(k) for k in ("id", "path", "bytes", "warnings")}))
        result["assets"].append(exr)
        # Overcast sky: a weaker directional sun.
        s.call("scene.patch", {"patch": to_patch([{"op": "replace", "entity": "sun",
                                                   "path": "/components/DirectionalLight/intensity_lux",
                                                   "value": 25000.0}], entities(s))})
        capture(s, args.out, "ha_after_1080p.png")
        result["profile"] = s.call("render.profile_frame", {"frames": 300, "warmup_frames": 600})
        s.call("scene.save", {"scene_path": after})
    finally:
        s.close()
    result["validation_errors_log"] = s.validation_errors()
    with open(os.path.join(ROOT, "out", "ha_assemble.json"), "w", encoding="utf-8") as f:
        json.dump(result, f, indent=1)
    p = result["profile"]
    print({k: p.get(k) for k in ("p50_ms", "p99_ms", "validation_errors", "frame_time_ms")}, "log errors", result["validation_errors_log"])


if __name__ == "__main__":
    main()
