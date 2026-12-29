"""물 경계선 비교: 끔 | 기준 커밋 켬 | 새 빌드 켬. 셋 모두 파문과 물 튐은 켜져 있다.

  python -P docs/experiments/interactive_water/tools/meniscus_compare.py <기준 소스 폴더> [장면:카메라:건너뛸 스텝 ...]

영상(WebP), 시트(JPEG), 원본 크기 PNG를 %LOCALAPPDATA%/YunReal/water_shots에 meniscus_v2_* 이름으로 둔다.
"""
import importlib.util
import json
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("capture", HERE / "capture.py")
capture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(capture)
EXE = capture.EXE.relative_to(capture.REPO)
FRAMES = 45  # 2 steps each: 1.5 s


def clip(root, state, scene, cam, skip):
    data = json.loads((capture.ROOT / "scenes" / f"{scene}.yun.scene.json").read_text(encoding="utf-8"))
    for e in data["entities"]:
        if state == "off" and "WaterSurface" in e["components"]:
            e["components"]["WaterSurface"]["meniscus_strength"] = 0.0
    tag = f"meniscus_{scene}_{cam}_{state}"
    path = root / "docs/experiments/interactive_water/scenes" / f"_tmp_{tag}.yun.scene.json"
    path.write_text(json.dumps(data), encoding="utf-8")
    out = root / "docs/experiments/interactive_water/out" / tag
    out.mkdir(parents=True, exist_ok=True)
    player = capture.Player(path.relative_to(root).as_posix(), tag, exe=root / EXE, cwd=root)
    images = []
    try:
        player.call("scene.prewarm", frames=2)
        player.call("sim.step", steps=skip)
        for _ in range(FRAMES):
            player.call("sim.step", steps=2)
            for old in out.glob("*.png"):
                old.unlink()
            player.call("render.capture_aov", width=1280, height=720, aovs=["lit"], frames=8, camera_entity=cam,
                        output_dir=out.relative_to(root).as_posix())
            images.append(Image.open(next(out.glob("*.png"))).convert("RGB"))
    finally:
        errors = player.close()
        path.unlink()
    print(f"{tag}: {len(images)} frames, validation errors {errors}", flush=True)
    return images


def row(images, size):
    w, h = size
    sheet = Image.new("RGB", (3 * w + 8, h), "white")
    d = ImageDraw.Draw(sheet)
    for k, (im, text) in enumerate(zip(images, ("line off", "5850717", "improved"))):
        sheet.paste(im.resize(size, Image.LANCZOS), (k * (w + 4), 0))
        d.rectangle((k * (w + 4) + 6, 6, k * (w + 4) + 70, 22), fill="black")
        d.text((k * (w + 4) + 10, 8), text, fill="white")
    return sheet


def main():
    base = Path(sys.argv[1]).resolve()
    jobs = sys.argv[2:] or ["pond_splash:stand:70", "pond_splash:line:70", "pond_splash:cam:10", "flooded_splash:cam:10"]
    for job in jobs:
        scene, cam, skip = job.split(":")
        with ThreadPoolExecutor(3) as pool:
            sides = [f.result() for f in [pool.submit(clip, r, s, scene, cam, int(skip)) for r, s in
                                          ((capture.REPO, "off"), (base, "5850717"), (capture.REPO, "improved"))]]
        out = capture.SHOTS / f"meniscus_v2_{scene}_{cam}"
        rows = [row(f, (640, 360)) for f in zip(*sides)]
        rows[0].save(f"{out}.webp", save_all=True, append_images=rows[1:], duration=33, loop=0, quality=85, method=2)
        # The still: native pixels, no scaling.
        middle = FRAMES * 2 // 3
        row([s[middle] for s in sides], (1280, 720)).save(f"{out}_sheet.jpg", quality=92)
        for s, name in zip(sides, ("off", "5850717", "improved")):
            s[middle].save(f"{out}_{name}_1280.png")


if __name__ == "__main__":
    main()
