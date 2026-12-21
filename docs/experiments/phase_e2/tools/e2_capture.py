# Item 212 (Phase E2): runtime captures of the D1-a characters.
#  1. Features off = bit identical: base (origin/main aa64146) player vs this item's player with
#     YR_ANIM_OZZ unset on Skyline 42 D1-a (walking androids, Camera + ViewDoor) and path D D12
#     (player), plus a rerun of the new player (determinism).
#  2. YR_ANIM_OZZ=1 (ozz SoA jobs) and YR_ANIM_OZZ=compress (optimizer keys) vs off on Skyline 42
#     D1-a: per-pixel differences and the densest differing 480x270 crop (2x, |diff| x8) into shots/.
# Same MCP steps (render.capture_aov lit, 1920x1080, 48 frames) in one fresh session per run.
#   python -P docs/experiments/phase_e2/tools/e2_capture.py --base <aa64146 yunreal_player.exe>
import argparse
import json
import os
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
E2 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(E2, "..", "..", ".."))
OUT_REL = "docs/experiments/phase_e2/out/cap"
RUN = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_a", "tools", "mcp_run.py")
NEW = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
SCENES = {
    "skyline42_d1a": ("samples/skyline42/skyline42_d1a.yun.scene.json", ("Camera", "ViewDoor")),
    "pathd_d12": ("docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json", ("player",)),
}


def capture(tag, exe, key, env=None):
    scene, cams = SCENES[key]
    steps = [{"tool": "render.capture_aov",
              "args": {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 48,
                       "output_dir": f"{OUT_REL}/{key}/{tag}/{cam}", "camera_entity": cam}} for cam in cams]
    os.makedirs(os.path.join(E2, "out"), exist_ok=True)
    path = os.path.join(E2, "out", f"steps_{key}_{tag}.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(steps, f)
    full_env = {k: v for k, v in os.environ.items() if k not in ("YR_ANIM_OZZ", "YR_SKINNED_LOD", "YR_MESH_CACHE_DIR")}
    full_env.update(env or {})
    subprocess.run([sys.executable, "-P", RUN, path, "--exe", exe, "--scene", scene,
                    "--log", os.path.join(E2, "out", f"{key}_{tag}_stderr.log"), "--max-chars", "160"],
                   cwd=REPO, check=True, env=full_env)


def load(key, tag, cam):
    return np.asarray(Image.open(os.path.join(REPO, OUT_REL, key, tag, cam, "lit.png")).convert("RGB"), dtype=np.int16)


def diff(key, x, y, cam):
    d = np.abs(load(key, x, cam) - load(key, y, cam)).max(axis=2)
    return {"pixels_differing": int((d > 0).sum()), "pixels_over_8": int((d > 8).sum()), "max": int(d.max())}


def sheet(key, cam, off_tag, on_tag, name, labels):
    off, on = load(key, off_tag, cam), load(key, on_tag, cam)
    d = np.abs(off - on).max(axis=2)
    _, x, y = max(((int((d[y:y + 270, x:x + 480] > 4).sum()), x, y) for y in range(0, 810, 30) for x in range(0, 1440, 40)))
    tiles = [Image.fromarray(t.astype(np.uint8)).resize((960, 540), Image.NEAREST)
             for t in (off[y:y + 270, x:x + 480], on[y:y + 270, x:x + 480],
                       np.stack([np.clip(d[y:y + 270, x:x + 480] * 8, 0, 255)] * 3, -1))]
    out = Image.new("RGB", (960 * 3 + 20, 570), (0, 0, 0))
    dr = ImageDraw.Draw(out)
    for i, (t, label) in enumerate(zip(tiles, labels + ("|diff| x8",))):
        out.paste(t, (i * 970, 30))
        dr.text((i * 970 + 6, 8), label, fill=(255, 255, 255))
    shots = os.path.join(E2, "shots")
    os.makedirs(shots, exist_ok=True)
    out.save(os.path.join(shots, f"{name}_crop.jpg"), quality=92)
    Image.fromarray(off.astype(np.uint8)).save(os.path.join(shots, f"{name}_off.jpg"), quality=92)
    Image.fromarray(on.astype(np.uint8)).save(os.path.join(shots, f"{name}_on.jpg"), quality=92)
    return [x, y]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", required=True)
    ap.add_argument("--new", default=NEW)
    a = ap.parse_args()
    res = []
    for key in SCENES:
        capture("base", a.base, key)
        capture("new", a.new, key)
        capture("new_rerun", a.new, key)
        for cam in SCENES[key][1]:
            for label, x, y in (("base vs new (off)", "base", "new"), ("new vs new rerun", "new", "new_rerun")):
                r = {"scene": key, "camera": cam, "pair": label, **diff(key, x, y, cam)}
                res.append(r)
                print(r, flush=True)
    key = "skyline42_d1a"
    capture("ozz", a.new, key, {"YR_ANIM_OZZ": "1"})
    capture("ozz_rerun", a.new, key, {"YR_ANIM_OZZ": "1"})
    capture("ozz_compress", a.new, key, {"YR_ANIM_OZZ": "compress"})
    crops = {}
    for cam in SCENES[key][1]:
        for label, x, y in (("off vs YR_ANIM_OZZ=1", "new", "ozz"), ("ozz vs ozz rerun", "ozz", "ozz_rerun"),
                            ("off vs YR_ANIM_OZZ=compress", "new", "ozz_compress")):
            r = {"scene": key, "camera": cam, "pair": label, **diff(key, x, y, cam)}
            res.append(r)
            print(r, flush=True)
    crops["ozz"] = sheet(key, "Camera", "new", "ozz", "e2_ozz_d1a",
                         ("scalar CharacterRig (default)", "YR_ANIM_OZZ=1 (ozz SoA)"))
    crops["ozz_compress"] = sheet(key, "Camera", "new", "ozz_compress", "e2_ozz_compress_d1a",
                                  ("scalar CharacterRig (default)", "YR_ANIM_OZZ=compress (0.5 mm optimizer)"))
    os.makedirs(os.path.join(E2, "results"), exist_ok=True)
    with open(os.path.join(E2, "results", "e2_capture.json"), "w", encoding="utf-8") as f:
        json.dump({"capture": "1920x1080, render.capture_aov lit, 48 frames", "crops": crops, "results": res}, f, indent=1)
    copy = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_e2_shots")
    os.makedirs(copy, exist_ok=True)
    for p in os.listdir(os.path.join(E2, "shots")):
        if p.startswith("e2_ozz"):
            shutil.copy(os.path.join(E2, "shots", p), os.path.join(copy, p))


if __name__ == "__main__":
    main()
