# Item 211 (Phase E1): features off = bit identical. Base (origin/main e42161e) player vs this item's
# player with every E1 option at its default (no YR_MESH_CACHE_DIR / YR_SKINNED_LOD, meshlet
# optimization off) on path D D12 (player + review_cam), the Upsilon greybox v1/v2/v3, Skyline 42 D1-a
# (skinned characters) / D1-c / D1-d; plus, on the new player only, the opt-in .yrscene mesh cache
# (lossless) cold (writes the cache) and warm (reads it) vs the cache off. Same MCP steps
# (render.capture_aov lit, 1920x1080, 48 frames) in one fresh session per exe and scene, then a
# per-pixel diff. Captures go to out/bitcap (git-ignored).
#   python -P docs/experiments/phase_e1/tools/bit_identity.py --base <e42161e yunreal_player.exe>
import argparse
import json
import os
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
E1 = os.path.dirname(HERE)  # docs/experiments/phase_e1
REPO = os.path.abspath(os.path.join(E1, "..", "..", ".."))
OUT_REL = "docs/experiments/phase_e1/out/bitcap"
RUN = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_a", "tools", "mcp_run.py")
NEW = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
SCENES = {
    "pathd_d12": ("docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json", ("player", "review_cam")),
    "upsilon_core": ("samples/upsilon/upsilon_core.yun.scene.json", ("ViewEntry", "ViewDoorApproach")),
    "upsilon_v2": ("samples/upsilon/upsilon_v2.yun.scene.json", ("ViewDoorApproach", "ViewMachineRoom")),
    "upsilon_v3": ("samples/upsilon/upsilon_v3.yun.scene.json", ("ViewValve", "ViewAirlock")),
    "skyline42_d1a": ("samples/skyline42/skyline42_d1a.yun.scene.json", ("Camera", "ViewDoor")),
    "skyline42_d1c": ("samples/skyline42/skyline42_d1c.yun.scene.json", ("Camera", "ViewStudy")),
    "skyline42_d1d": ("samples/skyline42/skyline42_d1d.yun.scene.json", ("Camera", "ViewTerrace")),
}
# New player only: .yrscene cache cold / warm vs off on scenes with glTF models.
CACHE_SCENES = ("upsilon_v2", "upsilon_v3")
CACHE_DIR = os.path.join(E1, "out", "mesh_cache")


def capture(tag, exe, key, env=None):
    scene, cams = SCENES[key]
    steps = [{"tool": "render.capture_aov",
              "args": {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 48,
                       "output_dir": f"{OUT_REL}/{key}/{tag}/{cam}", "camera_entity": cam}} for cam in cams]
    os.makedirs(os.path.join(E1, "out"), exist_ok=True)
    path = os.path.join(E1, "out", f"steps_{key}_{tag}.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(steps, f)
    full_env = dict(os.environ)
    for k in ("YR_MESH_CACHE_DIR", "YR_MESH_CACHE_QUANTIZE", "YR_SKINNED_LOD"):
        full_env.pop(k, None)
    full_env.update(env or {})
    subprocess.run([sys.executable, "-P", RUN, path, "--exe", exe, "--scene", scene,
                    "--log", os.path.join(E1, "out", f"{key}_{tag}_stderr.log"), "--max-chars", "160"],
                   cwd=REPO, check=True, env=full_env)


def diff(a, b):
    x = np.asarray(Image.open(a).convert("RGBA"), dtype=np.int16)
    y = np.asarray(Image.open(b).convert("RGBA"), dtype=np.int16)
    d = np.abs(x - y)
    return {"max": int(d.max()), "sum": int(d.sum()), "pixels_differing": int((d.max(axis=2) > 0).sum())}


def compare(out, key, pairs):
    _, cams = SCENES[key]
    for label, x, y in pairs:
        for cam in cams:
            r = diff(os.path.join(REPO, OUT_REL, key, x, cam, "lit.png"), os.path.join(REPO, OUT_REL, key, y, cam, "lit.png"))
            out.append({"scene": SCENES[key][0], "pair": label, "camera": cam, **r})
            print(key, label, cam, r, flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", required=True)
    ap.add_argument("--new", default=NEW)
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    only = set(filter(None, a.only.split(",")))
    out = []
    for key in SCENES:
        if only and key not in only:
            continue
        capture("base", a.base, key)
        capture("new", a.new, key)
        capture("new_rerun", a.new, key)
        compare(out, key, (("base vs new", "base", "new"), ("new vs new (rerun)", "new", "new_rerun")))
    for key in CACHE_SCENES:
        if only and key not in only:
            continue
        shutil.rmtree(CACHE_DIR, ignore_errors=True)
        env = {"YR_MESH_CACHE_DIR": CACHE_DIR}
        capture("cache_cold", a.new, key, env)
        files = len(os.listdir(CACHE_DIR)) if os.path.isdir(CACHE_DIR) else 0
        capture("cache_warm", a.new, key, env)
        print(key, "cache files", files, flush=True)
        out.append({"scene": SCENES[key][0], "pair": "cache files written", "count": files})
        compare(out, key, (("cache off vs cold (writes .yrscene)", "new", "cache_cold"),
                           ("cache off vs warm (reads .yrscene)", "new", "cache_warm")))
    os.makedirs(os.path.join(E1, "results"), exist_ok=True)
    with open(os.path.join(E1, "results", "bit_identity.json"), "w", encoding="utf-8") as f:
        json.dump({"capture": "1920x1080, render.capture_aov lit, 48 frames", "results": out}, f, indent=1)


if __name__ == "__main__":
    main()
