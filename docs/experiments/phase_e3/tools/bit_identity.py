# Item 213 (Phase E3): features off = bit identical. Base player (origin/main aa64146, release, run with
# cwd = a folder holding that commit's shaders/ and sdk/) vs this item's player on scenes that use neither
# Terrain.control_map nor VoxelVolume: path D D12 (player + review_cam), Upsilon core/v2/v3, Skyline 42
# D1-a/D1-c/D1-d, plus the E3 splat-8 terrain scene (the clipmap path the control map variant branches off).
# Same MCP steps (render.capture_aov lit, 1920x1080, 48 frames) in one fresh session per exe and scene;
# new player twice (rerun) to show run-to-run noise is 0. Captures go to out/bitcap (git-ignored).
#   python -P docs/experiments/phase_e3/tools/bit_identity.py --base <aa64146 yunreal_player.exe> --base-cwd <dir>
import argparse
import json
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_session import E3, PLAYER, REPO, Session  # noqa: E402

OUT = os.path.join(E3, "out", "bitcap")
SCENES = {
    "pathd_d12": ("docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json", ("player", "review_cam")),
    "upsilon_core": ("samples/upsilon/upsilon_core.yun.scene.json", ("ViewEntry", "ViewDoorApproach")),
    "upsilon_v2": ("samples/upsilon/upsilon_v2.yun.scene.json", ("ViewDoorApproach", "ViewMachineRoom")),
    "upsilon_v3": ("samples/upsilon/upsilon_v3.yun.scene.json", ("ViewValve", "ViewAirlock")),
    "skyline42_d1a": ("samples/skyline42/skyline42_d1a.yun.scene.json", ("Camera", "ViewDoor")),
    "skyline42_d1c": ("samples/skyline42/skyline42_d1c.yun.scene.json", ("Camera", "ViewStudy")),
    "skyline42_d1d": ("samples/skyline42/skyline42_d1d.yun.scene.json", ("Camera", "ViewTerrace")),
    "e3_terrain_splat8": ("docs/experiments/phase_e3/out/scenes/terrain_splat8.yun.scene.json", ("Cam", "CamNear")),
}


def capture(tag, exe, cwd, key):
    scene, cams = SCENES[key]
    with Session(os.path.join(REPO, scene), os.path.join(OUT, f"{key}_{tag}.log"), exe=exe, cwd=cwd) as s:
        for cam in cams:
            s.call("render.capture_aov", {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 48,
                                          "output_dir": os.path.join(OUT, key, tag, cam), "camera_entity": cam})
    return s.validation_errors()


def diff(a, b):
    x = np.asarray(Image.open(a).convert("RGBA"), dtype=np.int16)
    y = np.asarray(Image.open(b).convert("RGBA"), dtype=np.int16)
    d = np.abs(x - y)
    return {"max": int(d.max()), "sum": int(d.sum()), "pixels_differing": int((d.max(axis=2) > 0).sum())}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", required=True)
    ap.add_argument("--base-cwd", required=True)
    ap.add_argument("--new", default=PLAYER)
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    only = set(filter(None, a.only.split(",")))
    out = []
    for key, (scene, cams) in SCENES.items():
        if only and key not in only:
            continue
        errors = {"base": capture("base", a.base, a.base_cwd, key),
                  "new": capture("new", a.new, REPO, key),
                  "new_rerun": capture("new_rerun", a.new, REPO, key)}
        for label, x, y in (("base vs new", "base", "new"), ("new vs new (rerun)", "new", "new_rerun")):
            for cam in cams:
                r = diff(os.path.join(OUT, key, x, cam, "lit.png"), os.path.join(OUT, key, y, cam, "lit.png"))
                out.append({"scene": scene, "pair": label, "camera": cam, **r, "validation_errors": errors})
                print(key, label, cam, r, errors, flush=True)
    os.makedirs(os.path.join(E3, "results"), exist_ok=True)
    name = "bit_identity.json" if not only else f"bit_identity_{'_'.join(sorted(only))}.json"
    with open(os.path.join(E3, "results", name), "w", encoding="utf-8") as f:
        json.dump({"capture": "1920x1080, render.capture_aov lit, 48 frames", "results": out}, f, indent=1)


if __name__ == "__main__":
    main()
