# Path D view captures for FLIP / screenshots: one fresh player per view (same frame clock), wind off,
# 1920x1080, `lit` AOV at frame 48 (as the D9/D10 captures). Measurement only: no scene data is written.
#   python -P capture_views.py --scene <abs scene> --out <abs dir> [--repo <checkout>] [--views a,b] [--patch j.json]
# --repo picks the checkout whose mcp_run.py, player build and shaders run (e.g. an older worktree for
# regression baselines). --patch adds scene.patch ops (JSON list) before every capture.
import argparse
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", "..", ".."))
WIND_ENTITY = 62  # WindSettings in forest_cabin_d10 / d11

# name: (camera_entity or None, review_cam Transform override or None)
VIEWS = {
    "review_cam": ("review_cam", None),
    "player": (None, None),
    "lake": ("review_cam", {"position": [24, 1.7, -20], "rotation_euler_deg": [2, -45, 0]}),
    "cabin": ("review_cam", {"position": [4, 1.7, -2.5], "rotation_euler_deg": [2, -130, 0]}),
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--scene", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--repo", default=REPO)
    ap.add_argument("--views", default=",".join(VIEWS))
    ap.add_argument("--view-json", default="", help="extra views: JSON {name: [camera_entity, transform]}")
    ap.add_argument("--patch", default="")
    ap.add_argument("--frames", type=int, default=48)
    a = ap.parse_args()
    views = dict(VIEWS)
    if a.view_json:
        with open(a.view_json, encoding="utf-8") as f:
            views.update({k: tuple(v) for k, v in json.load(f).items()})
    extra = []
    if a.patch:
        with open(a.patch, encoding="utf-8") as f:
            extra = json.load(f)
    mcp = os.path.join(a.repo, "docs", "experiments", "prompt_to_scene", "scene_a", "tools", "mcp_run.py")
    for name in a.views.split(","):
        cam, tr = views[name]
        patch = [{"op": "replace", "path": f"/entities/{WIND_ENTITY}/components/WindSettings/enabled", "value": False}]
        patch += extra
        if tr is not None:
            patch.append({"op": "replace", "path": "/entities/1/components/Transform", "value": tr})
        cap = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": a.frames,
               "output_dir": os.path.join(a.out, name).replace("\\", "/")}
        if cam:
            cap["camera_entity"] = cam
        steps = [{"tool": "scene.patch", "args": {"patch": patch}}, {"tool": "render.capture_aov", "args": cap}]
        os.makedirs(a.out, exist_ok=True)
        fd, path = tempfile.mkstemp(suffix=".json", prefix=f"cap_{name}_")
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(steps, f)
        r = subprocess.run([sys.executable, "-P", mcp, path, "--scene", a.scene, "--max-chars", "160",
                            "--log", os.path.join(a.out, f"{name}_stderr.log")])
        os.remove(path)
        if r.returncode != 0:
            return r.returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
