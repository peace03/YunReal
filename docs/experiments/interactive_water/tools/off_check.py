"""꺼짐 0px 확인: 기준 커밋의 플레이어와 새 플레이어로 튐·메니스커스가 없는(파문은 켠) 물 장면을 그려 픽셀을 비교한다.

  python -P docs/experiments/interactive_water/tools/off_check.py <기준 플레이어 exe> <기준 소스 폴더>

기준 플레이어는 기준 소스 폴더에서 실행해 기준 셰이더를 쓴다. 기준끼리 두 번 그린 차이(잡음)도 함께 적는다.
"""
import json
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image

import importlib.util

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("capture", HERE / "capture.py")
capture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(capture)
REPO, OUT = capture.REPO, capture.OUT
P2S = REPO / "docs/experiments/prompt_to_scene"
SCENES = {"pond_splash:splash": None, "flooded_splash:splash": None, "pond_splash": None, "flooded_splash": None, "fft_ocean": REPO / "docs/experiments/fft_ocean/ocean_after.yun.scene.json",
          "coast": P2S / "stage3/coast/coast.yun.scene.json", "d12": P2S / "scene_d/forest_cabin_d12.yun.scene.json"}


def plain(name):
    """The scene without splash_* and meniscus_* keys: the base player draws its ripples too.
    name:splash keeps the splashes (they must not change when only the meniscus does)."""
    name, _, keep = name.partition(":")
    drop = ("meniscus_",) if keep else ("splash_", "meniscus_")
    src = capture.ROOT / "scenes" / f"{name}.yun.scene.json"
    scene = json.loads(src.read_text(encoding="utf-8"))
    for e in scene["entities"]:
        w = e["components"].get("WaterSurface", {})
        for k in [k for k in w if k.startswith(drop)]:
            del w[k]
    path = src.with_name(f"_tmp_plain_{name}_{keep}.yun.scene.json")
    path.write_text(json.dumps(scene), encoding="utf-8")
    return path


def shot(name, scene, side, exe, cwd):
    name, _, splash = name.partition(":")
    name += splash
    folder = Path(cwd) / "docs/experiments/interactive_water/out" / f"off_{name}_{side}"
    folder.mkdir(parents=True, exist_ok=True)
    for old in folder.glob("*.png"):
        old.unlink()
    p = capture.Player(scene, f"off_{name}_{side}", exe=exe, cwd=cwd)
    p.call("scene.prewarm", frames=2)
    images = []
    for steps in (44, 6, 10) if splash else (30, 30):  # the ball is in at about step 38
        p.call("sim.step", steps=steps)
        p.call("render.capture_aov", width=1280, height=720, aovs=["lit"], frames=8, output_dir=folder.relative_to(cwd).as_posix())
        images.append(np.asarray(Image.open(max(folder.glob("*.png"), key=lambda f: f.stat().st_mtime)).convert("RGB")).astype(int))
    return np.stack(images), p.close()


def main():
    old_exe, old_root = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    for name, scene in SCENES.items():
        if scene is None:
            scene = plain(name)
        with ThreadPoolExecutor(3) as pool:
            jobs = [pool.submit(shot, name, scene, *a) for a in (("base", old_exe, old_root), ("base2", old_exe, old_root), ("new", capture.EXE, REPO))]
            (a, ea), (b, _), (c, ec) = (j.result() for j in jobs)
        d, noise = np.abs(c - a), np.abs(b - a)
        print(f"{name}: new-base max {d.max()} ({(d.max(-1) > 0).sum()} px), base-base max {noise.max()} ({(noise.max(-1) > 0).sum()} px), "
              f"validation errors {ea}/{ec}, mean level {a.mean():.1f}", flush=True)
        if scene.name.startswith("_tmp_"):
            scene.unlink()


if __name__ == "__main__":
    main()
