# Item 214 (Phase E4): features off / no Effekseer effect = bit identical. Base (aa64146, E1 merge)
# release player vs this item's release player (built with YR_ENABLE_EFFEKSEER=ON, so the Effekseer
# backend exists but no scene below has an Effekseer VfxEffect) and, optionally, the same player built
# with the option OFF (--off). Scenes: path D D12 (player + review_cam, needs prepare_path_d.ps1), the
# Upsilon greybox, Skyline 42 D1-a, the cheap-fake engine VFX scenes (fire particles, smoke: the VFX
# gather now routes Effekseer paths away), and the E4 empty scene + converted trio (engine VFX recipes
# produced by vfx.convert_efkefc). Same MCP steps (render.capture_aov lit, 1920x1080, 48 frames) in one
# fresh session per exe and scene, then a per-pixel diff. Captures go to out/bitcap (git-ignored).
#   python -P docs/experiments/phase_e4/tools/bit_identity.py --base <aa64146 yunreal_player.exe> [--off <OFF exe>]
import argparse
import json
import os
import subprocess
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
E4 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(E4, "..", "..", ".."))
OUT_REL = "docs/experiments/phase_e4/out/bitcap"
RUN = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_a", "tools", "mcp_run.py")
NEW = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
CF = "docs/experiments/cheap_fake_rendering/scenes"
SCENES = {
    "pathd_d12": ("docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json", ("player", "review_cam")),
    "upsilon_core": ("samples/upsilon/upsilon_core.yun.scene.json", ("ViewEntry", "ViewDoorApproach")),
    "skyline42_d1a": ("samples/skyline42/skyline42_d1a.yun.scene.json", ("Camera", "ViewDoor")),
    "fx_fire_particles": (f"{CF}/fx_fire_particles.yun.scene.json", ("",)),
    "fx_smoke8": (f"{CF}/fx_smoke8.yun.scene.json", ("",)),
    "e4_none": ("docs/experiments/phase_e4/scenes/e4_none.yun.scene.json", ("",)),
    "e4_trio_converted": ("docs/experiments/phase_e4/scenes/e4_trio_converted.yun.scene.json", ("",)),
}


def capture(tag, exe, key):
    scene, cams = SCENES[key]
    steps = []
    for cam in cams:
        args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 48, "output_dir": f"{OUT_REL}/{key}/{tag}/{cam or 'default'}"}
        if cam:
            args["camera_entity"] = cam
        steps.append({"tool": "render.capture_aov", "args": args})
    os.makedirs(os.path.join(E4, "out"), exist_ok=True)
    path = os.path.join(E4, "out", f"steps_{key}_{tag}.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(steps, f)
    env = dict(os.environ)
    env.pop("YR_EFFEKSEER_THREADS", None)
    subprocess.run([sys.executable, "-P", RUN, path, "--exe", exe, "--scene", scene,
                    "--log", os.path.join(E4, "out", f"bit_{key}_{tag}_stderr.log"), "--max-chars", "160"],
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
    a = ap.parse_args()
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
    os.makedirs(os.path.join(E4, "results"), exist_ok=True)
    with open(os.path.join(E4, "results", "bit_identity.json"), "w", encoding="utf-8") as f:
        json.dump({"capture": "1920x1080, render.capture_aov lit, 48 frames", "results": out}, f, indent=1)


if __name__ == "__main__":
    main()
