"""0 px check of the default look: fixed cameras, fixed steps, one player process per scene.
   python zero.py shoot DIR [--exe player.exe] [--cwd root]    python zero.py diff DIR_A DIR_B"""
import argparse
import os
import sys
from concurrent.futures import ThreadPoolExecutor

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "docs", "experiments", "phase_h_b", "tools"))
from hb import D12, Mcp  # noqa: E402

S = os.path.join(REPO, "samples")
CASES = [("d12_player", D12, "player"), ("d12_review", D12, "review_cam"),
         ("arena", os.path.join(S, "03_vertical_slice/scenes/arena.yun.scene.json"), ""),
         ("fx", os.path.join(S, "fx/fx_showcase.yun.scene.json"), ""),
         ("skin", os.path.join(S, "skyline42/skyline42_j3_skin.yun.scene.json"), ""),
         ("director", os.path.join(S, "skyline42/skyline42_d1d.yun.scene.json"), "")]


def shoot(a):
    out = os.path.abspath(a.dirs[0])

    def one(case):
        name, scene, cam = case
        tmp = os.path.join(out, "log_" + name)
        os.makedirs(tmp, exist_ok=True)
        m = Mcp(argparse.Namespace(**{**vars(a), "tmp": tmp}), scene, 1280, 720)
        m.step(20)
        m.shot(os.path.join(out, name + ".png"), cam)
        m.close()
        print(name, flush=True)

    # Pictures, not timings: three players at a time.
    with ThreadPoolExecutor(3) as pool:
        list(pool.map(one, [c for c in CASES if not a.only or c[0] in a.only.split(",")]))


def diff(a):
    import numpy as np
    from PIL import Image
    bad = 0
    for name, _, _ in CASES:
        p = [os.path.join(d, name + ".png") for d in a.dirs]
        if not all(map(os.path.exists, p)):
            print(f"{name:12s} missing")
            bad += 1
            continue
        x, y = (np.asarray(Image.open(q).convert("RGB")).astype(int) for q in p)
        d = np.abs(x - y).max(axis=2)
        bad += int((d > 0).any())
        print(f"{name:12s} different px {int((d > 0).sum())}  max {int(d.max())}  mean luma {x.mean():.1f}")
    sys.exit(bool(bad))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["shoot", "diff"])
    ap.add_argument("dirs", nargs="+")
    ap.add_argument("--exe", default=os.path.join(REPO, "build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe"))
    ap.add_argument("--cwd", default=REPO)
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    globals()[a.what](a)
