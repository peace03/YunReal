# Item 191: close-up foliage captures of path D D12 (alder / shrub / fir from a few metres) through
# `yunreal_player --mcp` (scene_a/tools/mcp_run.py), for one player build ("new" = this worktree,
# "base" = the origin/main build tree given by --base-root).
#   python -P docs/experiments/veg_hotfix/tools/closeup.py --tag new_on [--root <tree>] [--env K=V ...]
#          [--patch '<json list of extra scene.patch ops>'] [--views a,b] [--seq 6] [--aovs lit,albedo]
# Captures land in <root>/docs/experiments/veg_hotfix/out/cap/<tag>/<view>[/seq_<i>]/<aov>.png.
import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
SCENE = "docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json"
CAM = 1  # review_cam entity index in forest_cabin_d12
WIND = 62  # WindSettings entity index

# name: (camera position, rotation_euler_deg [pitch, yaw, roll], fov)
VIEWS = {
    "alder_leaves": ([9.5, 4.5, 8.5], [20.0, -120.0, 0.0], 45.0),  # alder crown at 3-5 m (leaf cards, twigs)
    "canopy_up": ([13.0, 1.7, 10.5], [65.0, -136.0, 0.0], 70.0),   # under the alder, leaves against the sky
    "shrub": ([-1.0, 1.2, -1.9], [-18.0, -95.0, 0.0], 50.0),       # player spot: scanned shrubs, ferns, nettles
    "nettle": ([1.2, 1.1, -0.9], [-10.0, -135.0, 0.0], 40.0),      # nettle cards (black-backed cutout texture)
    "nettle_close": ([0.6, 1.4, -1.5], [-15.0, -135.0, 0.0], 30.0),
    "nettle_low": ([1.9, 0.35, -0.2], [30.0, -135.0, 0.0], 50.0),  # nettle leaves against the sky
    "pine": ([-0.5, 2.0, -5.5], [8.0, 45.0, 0.0], 40.0),           # pine_b twigs (black-backed cutout texture)
    "pine_close": ([-1.5, 2.2, -6.6], [5.0, 45.0, 0.0], 30.0),
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tag", required=True)
    ap.add_argument("--root", default=REPO, help="tree holding the player build and the scene")
    ap.add_argument("--env", nargs="*", default=[])
    ap.add_argument("--patch", default="[]", help="JSON list, or @file")
    ap.add_argument("--views", default=",".join(VIEWS))
    ap.add_argument("--view-json", default="{}", help='extra views {"name": [[x,y,z],[pitch,yaw,roll],fov]}')
    ap.add_argument("--aovs", default="lit,albedo")
    ap.add_argument("--frames", type=int, default=48)
    ap.add_argument("--seq", type=int, default=0, help="extra consecutive captures (2 frames apart)")
    ap.add_argument("--width", default="1920")
    ap.add_argument("--height", default="1080")
    a = ap.parse_args()
    extra = json.loads(open(a.patch[1:], encoding="utf-8").read() if a.patch.startswith("@") else a.patch)
    vj = a.view_json
    if vj.startswith("@"):
        with open(vj[1:], encoding="utf-8") as f:
            vj = f.read()
    VIEWS.update({k: tuple(v) for k, v in json.loads(vj).items()})
    steps = []
    for name in a.views.split(","):
        pos, rot, fov = VIEWS[name]
        ops = [
            {"op": "replace", "path": f"/entities/{CAM}/components/Transform/position", "value": pos},
            {"op": "replace", "path": f"/entities/{CAM}/components/Transform/rotation_euler_deg", "value": rot},
            {"op": "replace", "path": f"/entities/{CAM}/components/Camera/fov_deg", "value": fov},
        ] + extra
        steps.append({"tool": "scene.patch", "args": {"patch": ops}})
        out = f"docs/experiments/veg_hotfix/out/cap/{a.tag}/{name}"
        cap = {"width": int(a.width), "height": int(a.height), "aovs": a.aovs.split(","), "camera_entity": "review_cam"}
        steps.append({"tool": "render.capture_aov", "args": {**cap, "frames": a.frames, "output_dir": out}})
        for i in range(a.seq):
            steps.append({"tool": "render.capture_aov", "args": {**cap, "frames": 2, "output_dir": f"{out}/seq_{i}"}})
    out_dir = os.path.join(a.root, "docs", "experiments", "veg_hotfix", "out")
    os.makedirs(out_dir, exist_ok=True)
    steps_path = os.path.join(out_dir, f"steps_{a.tag}.json")
    with open(steps_path, "w", encoding="utf-8") as f:
        json.dump(steps, f, indent=1)
    env = dict(os.environ)
    for kv in a.env:
        k, v = kv.split("=", 1)
        env[k] = v
    runner = os.path.join(a.root, "docs", "experiments", "prompt_to_scene", "scene_a", "tools", "mcp_run.py")
    cmd = [sys.executable, "-P", runner, steps_path, "--scene", SCENE, "--log", os.path.join(out_dir, f"{a.tag}_stderr.log"),
           "--max-chars", "300", "--width", a.width, "--height", a.height]
    return subprocess.call(cmd, cwd=a.root, env=env)


if __name__ == "__main__":
    sys.exit(main())
