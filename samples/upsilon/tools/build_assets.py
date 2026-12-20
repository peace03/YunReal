"""Item 195 (Phase C2): builds the Upsilon v2 hard-surface kit through the engine's MCP tools:
mesh.generate (manifold CSG recipes -> assets/meshes/*.glb) and asset.condition (license gate,
unit / pivot, LODs, collision proxies incl. V-HACD hulls -> assets/conditioned/). Reports go to
docs/experiments/phase_c2/results/conditioner/.
  python -P samples/upsilon/tools/build_assets.py [--exe <yunreal_player>]
"""
import argparse
import glob
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
UPS = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(UPS, "..", ".."))
sys.path.insert(0, os.path.join(REPO, "scripts"))
from perf_gate import Player  # noqa: E402

RESULTS = os.path.join(REPO, "docs", "experiments", "phase_c2", "results", "conditioner")
# name -> (motion, collider): dynamic parts are gated (no triangle meshes), statics keep triangles.
CONDITION = {"valve_wheel": ("dynamic", "auto"), "pressure_door_leaf": ("dynamic", "auto"),
             "pressure_door_frame": ("static", "auto"), "terminal_console": ("static", "auto"),
             "lamp_cage": ("static", "auto")}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player",
                                                  "yunreal_player.exe"))
    a = ap.parse_args()
    os.makedirs(RESULTS, exist_ok=True)
    scene = os.path.join(UPS, "upsilon_core.yun.scene.json")
    log_path = os.path.join(os.environ.get("TEMP", "."), "c2_build_assets.log")
    pl = Player(a.exe, REPO, scene, 640, 360, False, log_path)
    summary = {"meshes": {}, "conditioned": {}}
    try:
        pl.call("scene.load", {"scene_path": scene})
        for path in sorted(glob.glob(os.path.join(UPS, "assets", "recipes", "*.json"))):
            name = os.path.splitext(os.path.basename(path))[0]
            r = json.loads(pl.call("mesh.generate", {"recipe_path": f"assets/recipes/{name}.json",
                                                     "output_path": f"assets/meshes/{name}.glb",
                                                     "overwrite": True, "strict": False}))
            summary["meshes"][name] = {k: r.get(k) for k in ("triangle_count", "vertex_count", "bytes", "build_ms")}
            summary["meshes"][name]["lint_ok"] = r.get("ok")
            summary["meshes"][name]["defects"] = [{k: d.get(k) for k in ("type", "part", "other_part", "value")} for d in r.get("lint", {}).get("defects", [])]
            print(f"mesh {name}: {r.get('triangle_count')} tris, lint ok={r.get('ok')}")
        for name, (motion, collider) in CONDITION.items():
            r = json.loads(pl.call("asset.condition", {
                "source_path": f"assets/meshes/{name}.glb", "dest_dir": "assets/conditioned", "name": name,
                "motion": motion, "collider": collider,
                "license": {"spdx": "self-generated", "author": "YunReal item 195",
                            "title": f"Upsilon kit: {name} (manifold CSG recipe assets/recipes/{name}.json)"}}))
            for k in ("source_path", "entity_path", "collision_path", "provenance_path"):
                if r.get(k):  # portable summary: paths relative to the sample folder
                    r[k] = os.path.relpath(r[k], UPS).replace(os.sep, "/")
            summary["conditioned"][name] = r
            print(f"condition {name}: {r['collider_shape']} hulls={r['hull_count']} fit={r['fit_ratio']:.3f} "
                  f"lods={[l['triangles'] for l in r['lods']]} ms={r['decompose_ms']:.0f}")
    finally:
        pl.close()
    with open(os.path.join(RESULTS, "build_assets.json"), "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=1)


if __name__ == "__main__":
    main()
