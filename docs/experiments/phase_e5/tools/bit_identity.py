# Item 215 (Phase E5): audio generation built in but unused = bit identical. Base (9ada870, E4 merge)
# release player vs this item's release player built with YR_ENABLE_AUDIO_GEN=ON (ONNX Runtime deployed,
# audio_gen MCP tools registered, no scene uses them) and, optionally, the same player built with the
# option OFF (--off). Scenes: path D D12 (player + review_cam, needs prepare_path_d.ps1), Upsilon
# core/v2/v3, Skyline 42 D1-a/c/d. Same MCP steps (render.capture_aov lit, 1920x1080, 48 frames) in one
# fresh session per exe and scene, then a per-pixel diff. Captures go to out/bitcap (git-ignored).
#   python -P docs/experiments/phase_e5/tools/bit_identity.py --base <9ada870 yunreal_player.exe> [--off <OFF exe>]
import argparse
import json
import os
import subprocess
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
E5 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(E5, "..", "..", ".."))
OUT_REL = "docs/experiments/phase_e5/out/bitcap"
RUN = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_a", "tools", "mcp_run.py")
NEW = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
SCENES = {
    "pathd_d12": ("docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json", ("player", "review_cam")),
    "upsilon_core": ("samples/upsilon/upsilon_core.yun.scene.json", ("ViewEntry", "ViewValveRoom")),
    "upsilon_v2": ("samples/upsilon/upsilon_v2.yun.scene.json", ("ViewEntry", "ViewValve")),
    "upsilon_v3": ("samples/upsilon/upsilon_v3.yun.scene.json", ("ViewDoorApproach", "ViewTerminalRoom")),
    "skyline42_d1a": ("samples/skyline42/skyline42_d1a.yun.scene.json", ("Camera", "ViewDoor")),
    "skyline42_d1c": ("samples/skyline42/skyline42_d1c.yun.scene.json", ("Camera", "ViewStudy")),
    "skyline42_d1d": ("samples/skyline42/skyline42_d1d.yun.scene.json", ("Camera", "ViewLiving")),
}


def capture(tag, exe, key):
    scene, cams = SCENES[key]
    steps = []
    for cam in cams:
        args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 48, "output_dir": f"{OUT_REL}/{key}/{tag}/{cam or 'default'}"}
        if cam:
            args["camera_entity"] = cam
        steps.append({"tool": "render.capture_aov", "args": args})
    os.makedirs(os.path.join(E5, "out"), exist_ok=True)
    path = os.path.join(E5, "out", f"steps_{key}_{tag}.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(steps, f)
    env = dict(os.environ)
    subprocess.run([sys.executable, "-P", RUN, path, "--exe", exe, "--scene", scene,
                    "--log", os.path.join(E5, "out", f"bit_{key}_{tag}_stderr.log"), "--max-chars", "160"],
                   cwd=REPO, check=True, env=env)


def diff(a, b):
    x = np.asarray(Image.open(a).convert("RGBA"), dtype=np.int16)
    y = np.asarray(Image.open(b).convert("RGBA"), dtype=np.int16)
    d = np.abs(x - y)
    return {"max": int(d.max()), "sum": int(d.sum()), "pixels_differing": int((d.max(axis=2) > 0).sum())}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", required=True)
    ap.add_argument("--new", default=NEW)
    ap.add_argument("--off", default="")
    ap.add_argument("--only", default="")
    ap.add_argument("--reruns", type=int, default=0,
                    help="cold-start check: N more captures per exe for --only scenes, all-pairs diff -> bit_identity_reruns.json")
    a = ap.parse_args()
    if a.reruns:
        return reruns(a)
    only = set(filter(None, a.only.split(",")))
    exes = [("base", a.base), ("new", a.new), ("new_rerun", a.new)] + ([("off", a.off)] if a.off else [])
    out = []
    for key, (scene, cams) in SCENES.items():
        if only and key not in only:
            continue
        if not os.path.isfile(os.path.join(REPO, scene)):
            print("skip (missing)", scene, flush=True)
            continue
        for tag, exe in exes:
            capture(tag, exe, key)
        for label, x, y in [("base vs new", "base", "new"), ("new vs new (rerun)", "new", "new_rerun")] + \
                           ([("base vs OFF build", "base", "off")] if a.off else []):
            for cam in cams:
                c = cam or "default"
                r = diff(os.path.join(REPO, OUT_REL, key, x, c, "lit.png"), os.path.join(REPO, OUT_REL, key, y, c, "lit.png"))
                out.append({"scene": scene, "pair": label, "camera": c, **r})
                print(key, label, c, r, flush=True)
    os.makedirs(os.path.join(E5, "results"), exist_ok=True)
    with open(os.path.join(E5, "results", "bit_identity.json"), "w", encoding="utf-8") as f:
        json.dump({"capture": "1920x1080, render.capture_aov lit, 48 frames", "results": out}, f, indent=1)


def reruns(a):
    """Extra fresh-session captures (base_rK / new_rK) next to the main run's, then every pair."""
    import itertools
    only = set(filter(None, a.only.split(","))) or set(SCENES)
    out = []
    for key in [k for k in SCENES if k in only]:
        tags = ["base", "new", "new_rerun"]
        for k in range(1, a.reruns + 1):
            for tag, exe in ((f"base_r{k}", a.base), (f"new_r{k}", a.new)):
                capture(tag, exe, key)
                tags.append(tag)
        for cam in SCENES[key][1]:
            c = cam or "default"
            for x, y in itertools.combinations(tags, 2):
                r = diff(os.path.join(REPO, OUT_REL, key, x, c, "lit.png"), os.path.join(REPO, OUT_REL, key, y, c, "lit.png"))
                out.append({"scene": SCENES[key][0], "pair": f"{x} vs {y}", "camera": c, **r})
                print(key, x, "vs", y, c, r, flush=True)
    with open(os.path.join(E5, "results", "bit_identity_reruns.json"), "w", encoding="utf-8") as f:
        json.dump({"capture": "1920x1080, render.capture_aov lit, 48 frames, one fresh session per capture", "results": out}, f, indent=1)


if __name__ == "__main__":
    main()
