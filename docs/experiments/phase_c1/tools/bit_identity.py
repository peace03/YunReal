# Item 194: path D d12 pixel identity, base (origin/main 8f7cf1f) player vs this item's player.
# Same MCP steps (render.capture_aov lit, 1920x1080, 48 frames, player + review_cam) in one fresh
# session per exe, then a per-pixel diff. Captures go to out/cap (not committed).
#   python -P docs/experiments/phase_c1/tools/bit_identity.py --base <base yunreal_player.exe>
import argparse
import json
import os
import subprocess
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
C1 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(C1, "..", "..", ".."))
OUT_REL = "docs/experiments/phase_c1/out/cap"
SCENE = "docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json"
RUN = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_a", "tools", "mcp_run.py")
NEW = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
CAMS = ("player", "review_cam")


def capture(tag, exe):
    steps = [{"tool": "render.capture_aov",
              "args": {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 48,
                       "output_dir": f"{OUT_REL}/{tag}/{cam}", "camera_entity": cam}} for cam in CAMS]
    os.makedirs(os.path.join(C1, "out"), exist_ok=True)
    path = os.path.join(C1, "out", f"steps_{tag}.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(steps, f)
    subprocess.run([sys.executable, "-P", RUN, path, "--exe", exe, "--scene", SCENE,
                    "--log", os.path.join(C1, "out", f"{tag}_stderr.log"), "--max-chars", "160"],
                   cwd=REPO, check=True)


def diff(a, b):
    x = np.asarray(Image.open(a).convert("RGBA"), dtype=np.int16)
    y = np.asarray(Image.open(b).convert("RGBA"), dtype=np.int16)
    d = np.abs(x - y)
    return {"max": int(d.max()), "sum": int(d.sum()), "pixels_differing": int((d.max(axis=2) > 0).sum())}


ap = argparse.ArgumentParser()
ap.add_argument("--base", required=True)
ap.add_argument("--new", default=NEW)
a = ap.parse_args()
capture("base", a.base)
capture("new", a.new)
capture("new_rerun", a.new)
out = []
for label, x, y in (("base vs new", "base", "new"), ("new vs new (rerun)", "new", "new_rerun")):
    for cam in CAMS:
        r = diff(os.path.join(REPO, OUT_REL, x, cam, "lit.png"), os.path.join(REPO, OUT_REL, y, cam, "lit.png"))
        out.append({"pair": label, "camera": cam, **r})
        print(label, cam, r)
with open(os.path.join(C1, "results", "bit_identity.json"), "w", encoding="utf-8") as f:
    json.dump({"scene": "forest_cabin_d12, 1920x1080, render.capture_aov lit, 48 frames", "results": out}, f, indent=1)
