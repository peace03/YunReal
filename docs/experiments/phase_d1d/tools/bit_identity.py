# Item 208: features off = bit identical. Base (origin/main 7d808e9) player vs this item's player on
# scenes without D1-d components: path D d12 (player + review_cam), the Upsilon greybox, v2, v3, the
# Skyline 42 D1-a rooftop and the D1-c unit 4207 with every forensic component on (two viewpoints
# each; the scan reveal is now limited to range_m); plus, on the new player only, the D1-d slice with
# every D1-d component off vs the same scene without them. Same MCP steps (render.capture_aov lit,
# 1920x1080, 48 frames) in one fresh session per exe and scene, then a per-pixel diff. Captures go to
# out/bitcap (not committed).
#   python -P docs/experiments/phase_d1d/tools/bit_identity.py --base <7d808e9 yunreal_player.exe>
import argparse
import json
import os
import subprocess
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
C3 = os.path.dirname(HERE)  # docs/experiments/phase_d1d
REPO = os.path.abspath(os.path.join(C3, "..", "..", ".."))
OUT_REL = "docs/experiments/phase_d1d/out/bitcap"
RUN = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_a", "tools", "mcp_run.py")
NEW = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
SCENES = {
    "pathd_d12": ("docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json", ("player", "review_cam")),
    "upsilon_core": ("samples/upsilon/upsilon_core.yun.scene.json", ("ViewEntry", "ViewDoorApproach")),
    "upsilon_v2": ("samples/upsilon/upsilon_v2.yun.scene.json", ("ViewDoorApproach", "ViewMachineRoom")),
    "upsilon_v3": ("samples/upsilon/upsilon_v3.yun.scene.json", ("ViewValve", "ViewAirlock")),
    "skyline42_d1a": ("samples/skyline42/skyline42_d1a.yun.scene.json", ("Camera", "ViewDoor")),
    "skyline42_d1c": ("samples/skyline42/skyline42_d1c.yun.scene.json", ("Camera", "ViewStudy")),
}
# New player only: D1-d components all off vs the same slice without them.
OFF_PAIR = ("samples/skyline42/skyline42_d1d_off.yun.scene.json", "samples/skyline42/skyline42_d1d_base.yun.scene.json",
            ("Camera", "ViewStudy", "ViewTerrace"))


def capture(tag, exe, key, scene=None, cams=None):
    if scene is None:
        scene, cams = SCENES[key]
    steps = [{"tool": "render.capture_aov",
              "args": {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 48,
                       "output_dir": f"{OUT_REL}/{key}/{tag}/{cam}", "camera_entity": cam}} for cam in cams]
    os.makedirs(os.path.join(C3, "out"), exist_ok=True)
    path = os.path.join(C3, "out", f"steps_{key}_{tag}.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(steps, f)
    subprocess.run([sys.executable, "-P", RUN, path, "--exe", exe, "--scene", scene,
                    "--log", os.path.join(C3, "out", f"{key}_{tag}_stderr.log"), "--max-chars", "160"],
                   cwd=REPO, check=True)


def diff(a, b):
    x = np.asarray(Image.open(a).convert("RGBA"), dtype=np.int16)
    y = np.asarray(Image.open(b).convert("RGBA"), dtype=np.int16)
    d = np.abs(x - y)
    return {"max": int(d.max()), "sum": int(d.sum()), "pixels_differing": int((d.max(axis=2) > 0).sum())}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", required=True)
    ap.add_argument("--new", default=NEW)
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    out = []
    for key, (scene, cams) in SCENES.items():
        if a.only and key not in a.only.split(","):
            continue
        capture("base", a.base, key)
        capture("new", a.new, key)
        capture("new_rerun", a.new, key)
        for label, x, y in (("base vs new", "base", "new"), ("new vs new (rerun)", "new", "new_rerun")):
            for cam in cams:
                r = diff(os.path.join(REPO, OUT_REL, key, x, cam, "lit.png"),
                         os.path.join(REPO, OUT_REL, key, y, cam, "lit.png"))
                out.append({"scene": scene, "pair": label, "camera": cam, **r})
                print(key, label, cam, r)
    if not a.only or "d1d_off" in a.only.split(","):
        off, base, cams = OFF_PAIR
        capture("off", a.new, "d1d_off", off, cams)
        capture("none", a.new, "d1d_off", base, cams)
        for cam in cams:
            r = diff(os.path.join(REPO, OUT_REL, "d1d_off", "off", cam, "lit.png"),
                     os.path.join(REPO, OUT_REL, "d1d_off", "none", cam, "lit.png"))
            out.append({"scene": off, "pair": "all D1-d off vs no D1-d components (new)", "camera": cam, **r})
            print("d1d_off", cam, r)
    os.makedirs(os.path.join(C3, "results"), exist_ok=True)
    with open(os.path.join(C3, "results", "bit_identity.json"), "w", encoding="utf-8") as f:
        json.dump({"capture": "1920x1080, render.capture_aov lit, 48 frames", "results": out}, f, indent=1)


if __name__ == "__main__":
    main()
