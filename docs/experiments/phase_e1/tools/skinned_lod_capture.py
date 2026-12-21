# Item 211 (Phase E1): Skyline 42 D1-a (24 VAT crowd members + walking androids) with the runtime
# character LODs position-only (default) vs YR_SKINNED_LOD=1, each twice (determinism check), then the
# full frames and the densest differing 480x270 crop (2x, with |diff| x8) into shots/.
#   python -P docs/experiments/phase_e1/tools/skinned_lod_capture.py [--exe <yunreal_player.exe>]
import argparse
import json
import os
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
E1 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(E1, "..", "..", ".."))
OUT = os.path.join(E1, "out", "skl")
RUN = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_a", "tools", "mcp_run.py")
EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
SCENE = "samples/skyline42/skyline42_d1a.yun.scene.json"


def capture(exe, tag, skinned):
    steps = [{"tool": "render.capture_aov", "args": {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 48,
                                                     "camera_entity": "Camera",
                                                     "output_dir": f"docs/experiments/phase_e1/out/skl/{tag}"}}]
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, f"steps_{tag}.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(steps, f)
    env = {k: v for k, v in os.environ.items() if k != "YR_SKINNED_LOD"}
    if skinned:
        env["YR_SKINNED_LOD"] = "1"
    subprocess.run([sys.executable, "-P", RUN, path, "--exe", exe, "--scene", SCENE,
                    "--log", os.path.join(OUT, f"{tag}.log"), "--max-chars", "160"], cwd=REPO, check=True, env=env)
    return np.asarray(Image.open(os.path.join(OUT, tag, "lit.png")).convert("RGB"), dtype=np.int16)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=EXE)
    a = ap.parse_args()
    off, off2 = capture(a.exe, "off", False), capture(a.exe, "off2", False)
    on, on2 = capture(a.exe, "on", True), capture(a.exe, "on2", True)
    d = np.abs(off - on).max(axis=2)
    res = {"off_vs_off_rerun_px": int((np.abs(off - off2).max(axis=2) > 0).sum()),
           "on_vs_on_rerun_px": int((np.abs(on - on2).max(axis=2) > 0).sum()),
           "off_vs_on_px": int((d > 0).sum()), "off_vs_on_px_over_8": int((d > 8).sum()), "off_vs_on_max": int(d.max())}
    best = max(((int((d[y:y + 270, x:x + 480] > 4).sum()), x, y) for y in range(0, 810, 30) for x in range(0, 1440, 40)))
    _, x, y = best
    tiles = [Image.fromarray(t.astype(np.uint8)).resize((960, 540), Image.NEAREST)
             for t in (off[y:y + 270, x:x + 480], on[y:y + 270, x:x + 480],
                       np.stack([np.clip(d[y:y + 270, x:x + 480] * 8, 0, 255)] * 3, -1))]
    sheet = Image.new("RGB", (960 * 3 + 20, 570), (0, 0, 0))
    dr = ImageDraw.Draw(sheet)
    for i, (t, label) in enumerate(zip(tiles, ("YR_SKINNED_LOD off (position-only LOD)", "YR_SKINNED_LOD=1 (skinned LOD)",
                                               "|diff| x8"))):
        sheet.paste(t, (i * 970, 30))
        dr.text((i * 970 + 6, 8), label, fill=(255, 255, 255))
    shots = os.path.join(E1, "shots")
    sheet.save(os.path.join(shots, "e1_skinned_lod_d1a_crop.jpg"), quality=92)
    Image.fromarray(off.astype(np.uint8)).save(os.path.join(shots, "e1_skinned_lod_d1a_off.jpg"), quality=92)
    Image.fromarray(on.astype(np.uint8)).save(os.path.join(shots, "e1_skinned_lod_d1a_on.jpg"), quality=92)
    with open(os.path.join(E1, "results", "skinned_lod_capture.json"), "w", encoding="utf-8") as f:
        json.dump({"crop_xy": [x, y], **res}, f, indent=1)
    copy = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_e1_shots")
    os.makedirs(copy, exist_ok=True)
    for p in ("e1_skinned_lod_d1a_crop.jpg", "e1_skinned_lod_d1a_off.jpg", "e1_skinned_lod_d1a_on.jpg"):
        shutil.copy(os.path.join(shots, p), os.path.join(copy, p))
    print(res)


if __name__ == "__main__":
    main()
