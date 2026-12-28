"""SimReady 시험 계측(헤드리스 MCP). GPU를 쓰는 단계는 gpu_exclusive.lock을 잡고 실행한다.

  python -P docs/experiments/simready/tools/measure.py condition   # 충돌체·LOD 오차·출처(props/에 저장)
  python -P docs/experiments/simready/tools/measure.py shots       # 소품별 원본/LOD0/LOD1/LOD2 + 전체 장면 -> 비교 시트
  python -P docs/experiments/simready/tools/measure.py gpu         # 빈 장면/원본/최적화 1080p GPU 시간, 3회 교차
  python -P docs/experiments/simready/tools/measure.py physics     # 5 cm 위에서 떨어뜨려 5초 뒤 자세
  python -P docs/experiments/simready/tools/measure.py credits     # 크레딧 화면 캡처와 넘침 검사
"""
import importlib.util
import json
import os
import statistics
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
import props as P  # noqa: E402

spec = importlib.util.spec_from_file_location("capture", P.REPO / "docs/experiments/interactive_water/tools/capture.py")
capture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(capture)
capture.OUT = P.OUT
SHOTS = Path(os.environ["LOCALAPPDATA"]) / "YunReal" / "simready_shots"
DOCS = P.ROOT / "shots"
RESULTS = P.ROOT / "results"


def player(tag, scene, size=(1920, 1080), validation=True):
    path = P.ROOT / f"_tmp_{tag}.yun.scene.json"  # next to the real scene: relative mesh paths stay valid
    P.write_json(path, scene)
    p = capture.Player(capture.rel(path), tag, size=size, validation=validation)
    p.temp = path
    return p


def close(p):
    errors = p.close()
    p.temp.unlink()
    log = p.log_path.read_text(encoding="utf-8", errors="replace")
    assert "placeholder sphere" not in log, p.log_path
    return errors


def condition():
    p = player("condition", P.scene("empty"))
    rows = {}
    for name, (sid, label, mass, *_, hulls) in P.PROPS.items():
        r = p.call("asset.condition", source_path=f"props/{name}.glb", dest_dir="props", name=name, pivot="origin", motion="dynamic",
                   collider="decompose" if hulls else "box", max_hulls=hulls or 1, mass_kg=mass, auto_lod=True,
                   license={"spdx": "CC-BY-4.0", "author": "NVIDIA", "source_url": f"{P.DATASET}/tree/main/{sid}", "title": sid})
        rows[name] = {k: r[k] for k in ("triangles", "lods", "auto_lod", "collider_shape", "hull_count", "fit_ratio", "mass_kg", "size_m", "warnings") if k in r}
        print(name, [l["triangles"] for l in r["lods"]], "hulls", r["hull_count"], "fit", round(r["fit_ratio"], 2), r["warnings"], flush=True)
    print("validation errors", close(p))
    P.write_json(RESULTS / "condition.json", rows)


VARIANTS = (("original", "원본", {"kind": "original"}), ("lod0", "최적화 LOD0", {}), ("lod1", "LOD1", {"lod": 1}), ("lod2", "LOD2", {"lod": 2}))


def shoot(tag, args):
    p = player(f"shot_{tag}", P.scene(**args))
    p.call("scene.prewarm", frames=2)
    folder = P.OUT / "shots" / tag
    folder.mkdir(parents=True, exist_ok=True)
    for cam, size in [("cam", (1920, 1080))] + [(f"cam_{n}", (720, 720)) for n in P.PROPS]:
        raw = folder / "raw"
        p.call("render.capture_aov", width=size[0], height=size[1], aovs=["lit"], frames=16, camera_entity=cam, output_dir=capture.rel(raw))
        max(raw.glob("*.png"), key=lambda f: f.stat().st_mtime).replace(folder / f"{cam}.png")
    return close(p)


def label(img, xy, text, size=26):
    d = ImageDraw.Draw(img)
    font = ImageFont.truetype("malgun.ttf", size)
    b = d.textbbox((xy[0] + 8, xy[1] + 4), text, font=font)
    d.rectangle((xy[0], xy[1], b[2] + 8, b[3] + 6), fill="black")
    d.text((xy[0] + 8, xy[1] + 4), text, fill="white", font=font)


def shots():
    with ThreadPoolExecutor(2) as pool:  # separate players; two fit in 8 GB of VRAM
        errors = dict(zip([v[0] for v in VARIANTS], pool.map(lambda v: shoot(v[0], v[2]), VARIANTS)))
    print("validation errors", errors)
    sheet()


def sheet():
    src = P.OUT / "shots"
    tris = json.loads((RESULTS / "condition.json").read_text(encoding="utf-8"))
    SHOTS.mkdir(parents=True, exist_ok=True)
    DOCS.mkdir(parents=True, exist_ok=True)
    s, names = 480, list(P.PROPS)
    for part in range(2):
        rows = names[part * 5:part * 5 + 5]
        out = Image.new("RGB", (s * 4 + 18, (s + 6) * len(rows)), "white")
        for y, name in enumerate(rows):
            source = json.loads((P.ROOT / "props" / f"{name}.optimize.json").read_text(encoding="utf-8"))["source_triangles"]
            count = [source] + [l["triangles"] for l in tris[name]["lods"]]
            for x, (tag, text, _) in enumerate(VARIANTS):
                at = (x * (s + 6), y * (s + 6))
                out.paste(Image.open(src / tag / f"cam_{name}.png").convert("RGB").resize((s, s), Image.LANCZOS), at)
                label(out, at, f"{P.PROPS[name][1]} · {text} · {count[x]:,}", 20)
        for folder in (SHOTS, DOCS):
            out.save(folder / f"compare_sheet_{part + 1}.jpg", quality=88)
    out = Image.new("RGB", (1920, 1080 * 2 + 6), "white")
    for y, (tag, text) in enumerate((("original", "원본"), ("lod0", "최적화(LOD 자동)"))):
        out.paste(Image.open(src / tag / "cam.png").convert("RGB"), (0, y * 1086))
        label(out, (0, y * 1086), text)
        Image.open(src / tag / "cam.png").convert("RGB").save(SHOTS / f"scene_{tag}.png")
    for folder in (SHOTS, DOCS):
        out.save(folder / "compare_scene.jpg", quality=88)
    print("sheets in", SHOTS, DOCS)


def gpu():
    """1080p medians. The clock ramps up during the first warm-up, then 60 frames per visit, sides alternated."""
    rows = {}
    for turn in range(3):
        for kind in ("empty", "original", "optimized"):
            p = player(f"gpu_{kind}", P.scene(kind), validation=False)
            p.call("scene.prewarm", frames=2)
            r = p.call("render.profile_frame", frames=120, warmup_frames=400)
            if turn == 0 and kind == "empty":
                (P.OUT / "profile_keys.json").write_text(json.dumps(r, indent=1), encoding="utf-8")
            rows.setdefault(kind, []).append(r)
            close(p)
            print(turn, kind, {k: v for k, v in r.items() if isinstance(v, (int, float))}, flush=True)
    P.write_json(P.OUT / "gpu_raw.json", rows)


def physics():
    p = player("physics", P.scene(lift=0.05))
    ids = list(P.PROPS)

    def poses():
        world = p.call("scene.inspect")
        return {e["id"]: e["components"]["Transform"] for e in world["entities"] if e["id"] in ids}

    start = poses()
    p.call("sim.step", steps=300)
    mid = poses()
    p.call("sim.step", steps=60)
    end = poses()
    rows = {}
    for i in ids:
        drop = end[i]["position"][1] - (start[i]["position"][1] - 0.05)
        slide = sum((a - b) ** 2 for a, b in zip(end[i]["position"][::2], start[i]["position"][::2])) ** 0.5
        drift = sum((a - b) ** 2 for a, b in zip(end[i]["position"], mid[i]["position"])) ** 0.5
        rows[i] = {"rest_height_mm": round(drop * 1000, 1), "slide_mm": round(slide * 1000, 1), "drift_last_1s_mm": round(drift * 1000, 2),
                   "rotation": [round(v, 2) for v in end[i]["rotation_euler_deg"]]}
        print(i, rows[i])
    print("validation errors", close(p))
    P.write_json(RESULTS / "physics.json", rows)


def credits():
    p = player("credits", P.scene("empty"))
    p.call("flow.status", enable=True, initial_screen="title", width=1280, height=720, strings=str(P.ROOT / "play.strings.json"))
    DOCS.mkdir(parents=True, exist_ok=True)
    SHOTS.mkdir(parents=True, exist_ok=True)
    p.call("ui.capture_screen", path=str(SHOTS / "credits_title_720p.png"), width=1280, height=720)
    p.call("flow.action", action="title.credits")
    for loc in ("ko", "en", "ja", "de"):
        p.call("ui.set_locale", locale=loc)
        p.call("flow.update", dt=0.3)
        for w, h in ((1280, 720), (1920, 1080)):
            r = p.call("ui.capture_screen", path=str(SHOTS / f"credits_{loc}_{h}p.png"), width=w, height=h)
            print(loc, h, r["screen"], "validation", r["validation_errors"])
    q = p.call("ui.audit_overflow", document="credits", locales=["ko", "en", "ja", "de"])
    print("overflow", q.get("passed"), q.get("total_overflows"))
    print("validation errors", close(p))
    Image.open(SHOTS / "credits_ko_720p.png").convert("RGB").save(DOCS / "credits_ko_720p.jpg", quality=88)


if __name__ == "__main__":
    {f.__name__: f for f in (condition, shots, sheet, gpu, physics, credits)}[sys.argv[1]]()
