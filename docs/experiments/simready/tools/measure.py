"""SimReady 시험 계측(헤드리스 MCP). GPU를 쓰는 단계는 gpu_exclusive.lock을 잡고 실행한다.

  python -P docs/experiments/simready/tools/measure.py condition   # 충돌체·LOD 오차·출처(props/에 저장)
  python -P docs/experiments/simready/tools/measure.py shots       # 원본/개선 전/개선 후 캡처 [태그...]
  python -P docs/experiments/simready/tools/measure.py sheet       # 캡처 -> v2_*.jpg 비교 시트
  python -P docs/experiments/simready/tools/measure.py gpu         # 빈 장면/원본/개선 전/개선 후 1080p GPU 시간, 3회 교차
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


# tag, scene arguments. "before" is commit 6d02a7e, "converter" the downloaded glb without fix_source.py.
VARIANTS = {"converter": {"kind": "converter"}, "original": {"kind": "original"},
            "before_lod0": {"kind": "before"}, "before_lod1": {"kind": "before", "lod": 1}, "before_lod2": {"kind": "before", "lod": 2},
            "after_lod0": {}, "after_lod1": {"lod": 1}, "after_lod2": {"lod": 2}}
DETAIL_LABELS = {"gauge": "압력계 확대", "pipe_end": "파이프 끝 확대"}
LOD_ROWS = ("ibc_tank", "chair", "water_pump", "pipe_bundle", "pipe_end")
MATERIAL_ROWS = ("drum_steel", "cabinet_file", "monitor", "pressure_tank")


def shoot(tag, args):
    p = player(f"shot_{tag}", P.scene(**args))
    p.call("scene.prewarm", frames=2)
    folder = P.OUT / "shots" / tag
    folder.mkdir(parents=True, exist_ok=True)
    views = [("cam", (1920, 1080))] + [(f"cam_{n}", (720, 720)) for n in P.PROPS] + [(c[0], (720, 720)) for c in P.DETAIL_CAMERAS]
    level = tag[-4:]
    if level in FAR_PX:  # what a 1080p, 55 degree view shows at the switch distance
        views += [(f"far_{level}_{n}", (FAR_PX[level],) * 2) for n in P.PROPS]
    for cam, size in views:
        raw = folder / "raw"
        p.call("render.capture_aov", width=size[0], height=size[1], aovs=["lit"], frames=16, camera_entity=cam, output_dir=capture.rel(raw))
        max(raw.glob("*.png"), key=lambda f: f.stat().st_mtime).replace(folder / f"{cam}.png")
    return close(p)


FAR_PX = {"lod1": 250, "lod2": 100}


def label(img, xy, text, size=26):
    d = ImageDraw.Draw(img)
    font = ImageFont.truetype("malgun.ttf", size)
    b = d.textbbox((xy[0] + 8, xy[1] + 4), text, font=font)
    d.rectangle((xy[0], xy[1], b[2] + 8, b[3] + 6), fill="black")
    d.text((xy[0] + 8, xy[1] + 4), text, fill="white", font=font)


def shots():
    tags = sys.argv[2:] or list(VARIANTS)
    with ThreadPoolExecutor(2) as pool:  # separate players; two fit in 8 GB of VRAM
        errors = dict(zip(tags, pool.map(lambda t: shoot(t, VARIANTS[t]), tags)))
    print("validation errors", errors)


def grid(file, rows, columns, picture, caption, side=480):
    out = Image.new("RGB", ((side + 6) * len(columns) - 6, (side + 6) * len(rows) - 6), "white")
    for y, row in enumerate(rows):
        for x, column in enumerate(columns):
            at = (x * (side + 6), y * (side + 6))
            img = Image.open(picture(row, column)).convert("RGB")
            out.paste(img.resize((side, side), Image.LANCZOS if img.width > side else Image.NEAREST), at)
            label(out, at, caption(row, column), side // 24)
    for folder in (SHOTS, DOCS):
        out.save(folder / file, quality=88)


def sheet():
    src = P.OUT / "shots"
    before = json.loads((P.OUT / "before" / "condition.json").read_text(encoding="utf-8"))
    SHOTS.mkdir(parents=True, exist_ok=True)
    report = {n: json.loads((P.ROOT / "props" / f"{n}.optimize.json").read_text(encoding="utf-8")) for n in P.PROPS}
    names = {"converter": "받은 그대로", "original": "원본(재질 복원)", "before": "개선 전", "after": "개선 후"}

    def caption(prop, tag):
        side, _, level = tag.partition("_lod")
        name = P.PROPS[prop][1] if prop in P.PROPS else DETAIL_LABELS[prop]
        if not level:
            return f"{name} · {names[side]}"
        if prop not in P.PROPS:
            return f"{name} · {names[side]} LOD{level}"
        count = (before[prop]["lods"][int(level)]["triangles"] if side == "before" else report[prop]["lod_triangles"][int(level)])
        return f"{name} · {names[side]} LOD{level} · {count:,}"

    levels = ["original", "before_lod1", "after_lod1", "before_lod2", "after_lod2"]
    close_up = lambda prop, tag: src / tag / f"cam_{prop}.png"  # noqa: E731
    grid("v2_lod_sheet.jpg", LOD_ROWS, levels, close_up, caption)
    grid("v2_lod_sheet_rest.jpg", [*(n for n in P.PROPS if n not in LOD_ROWS), "gauge"], levels, close_up, caption)
    grid("v2_lod_switch_distance.jpg", list(P.PROPS), levels[1:], lambda prop, tag: src / tag / f"far_{tag[-4:]}_{prop}.png", caption, 300)
    grid("v2_material_sheet.jpg", (*MATERIAL_ROWS, "gauge"), ("converter", "original", "before_lod0", "after_lod0"), close_up, caption)
    grid("v2_lod0_sheet.jpg", [*P.PROPS, *DETAIL_LABELS], ("original", "before_lod0", "after_lod0"), close_up, caption)
    out = Image.new("RGB", (1920, 1086 * 3 - 6), "white")
    for y, (tag, text) in enumerate((("original", "원본(재질 복원)"), ("before_lod0", "개선 전"), ("after_lod0", "개선 후"))):
        img = Image.open(src / tag / "cam.png").convert("RGB")
        out.paste(img, (0, y * 1086))
        label(out, (0, y * 1086), text)
        img.save(SHOTS / f"v2_scene_{tag}.png")
    for folder in (SHOTS, DOCS):
        out.save(folder / "v2_scene.jpg", quality=88)
    print("sheets in", SHOTS, DOCS)


def gpu():
    """1080p medians. The clock ramps up during the first warm-up, then 60 frames per visit, sides alternated."""
    rows = {}
    for turn in range(3):
        for kind in ("empty", "original", "before", "optimized"):
            p = player(f"gpu_{kind}", P.scene(kind), validation=False)
            p.call("scene.prewarm", frames=2)
            r = p.call("render.profile_frame", frames=120, warmup_frames=400)
            if turn == 0 and kind == "empty":
                (P.OUT / "profile_keys.json").write_text(json.dumps(r, indent=1), encoding="utf-8")
            rows.setdefault(kind, []).append(r)
            close(p)
            print(turn, kind, {k: v for k, v in r.items() if isinstance(v, (int, float))}, flush=True)
    P.write_json(P.OUT / "gpu_raw.json", rows)
    summary = {}
    for kind, runs in rows.items():
        last = runs[-1]
        passes = {x["pass_name"]: round(x["gpu_time_ms"], 3) for x in last["passes"] if x["gpu_time_ms"] >= 0.02}
        summary[kind] = {"gpu_ms_runs": [round(r["total_gpu_ms"], 3) for r in runs],
                         **{out: round(statistics.median(r[key] for r in runs), 3) for out, key in
                            (("gpu_ms", "total_gpu_ms"), ("frame_p50_ms", "p50_ms"), ("frame_p99_ms", "p99_ms"))},
                         "scene_draws": last["scene_draws"], "scene_materials": last["scene_materials"],
                         "material_texture_mb": round(last["material_texture_bytes"] / 1e6, 1), "vram_usage_mb": round(last["vram_usage_mb"]),
                         "lod_instances": last["mesh_lod_instances"], "triangles_all_passes": sum(x["triangles"] for x in last["passes"]), "passes_ms": passes}
    P.write_json(RESULTS / "gpu_v2.json", summary)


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
