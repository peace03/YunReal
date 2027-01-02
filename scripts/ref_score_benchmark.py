#!/usr/bin/env python3
"""합성 소품 장면으로 Phase 2의 Vulkan 재현·정체·100회 탐색을 검증한다."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
from quality_gate import DEFAULT_EXE, Session
from ref_score_optimize import Target
import score


SIZE = (512, 288)
TARGET = dict(x=0, y=0, height=3.5, lux=68000, pitch=-35, r=.24, g=.53, b=.32, rough=.38)
START = dict(x=.24, y=-.18, height=3.9, lux=52000, pitch=-45, r=.30, g=.47, b=.38, rough=.48)
AXES = [
    ("x", "cam", "camera_x", -.8, .8, .24, .005),
    ("y", "cam", "camera_y", -.6, .6, .18, .005),
    ("height", "cam", "ortho_height_m", 2.5, 5, .4, .01),
    ("lux", "sun", "light_lux", 24000, 100000, 16000, 100),
    ("pitch", "sun", "light_pitch", -75, -10, 10, .2),
    ("r", "middle", "base_r", .08, .75, .06, .002),
    ("g", "middle", "base_g", .10, .85, .06, .002),
    ("b", "middle", "base_b", .08, .80, .06, .002),
    ("rough", "middle", "roughness", .10, .85, .10, .003),
]


def put(path, obj):
    path.write_text(json.dumps(obj, ensure_ascii=False, indent=2), encoding="utf-8")


def make_scene(directory, name, values, hard=False):
    def entity(identifier, components):
        return dict(id=identifier, name=identifier, components=components)

    entities = [
        entity("cam", dict(Transform=dict(position=[values["x"], values["y"], 7]),
                           Camera=dict(primary=True, projection="orthographic",
                                       ortho_height_m=values["height"], far_plane=30))),
        entity("sun", dict(Transform=dict(rotation_euler_deg=[values["pitch"], 25, 0]),
                           DirectionalLight=dict(intensity_lux=values["lux"], color=[1, 1, 1],
                                                 cast_shadows=False))),
        entity("post", dict(PostProcessVolume=dict(taa_enabled=False, auto_exposure_enabled=False))),
    ]
    for key, x, color, rough in (
        ("left", -1.7, [.77, .11, .45] if hard else [.24, .39, .55], .56),
        ("middle", 0, [values[c] for c in "rgb"], values["rough"]),
        ("right", 1.7, [.59, .33, .17], .60),
    ):
        mat = f"{name}-{key}.yun.mat.json"
        put(directory / mat, dict(version="1.0", shader="pbr_deferred", alpha_mode="OPAQUE",
                                  scalars=dict(metallic=.08, roughness=rough),
                                  vectors=dict(base_color=[*color, 1])))
        entities.append(entity(key, dict(Transform=dict(position=[x, 0, 0], scale=[1.3] * 3),
                                        MeshRenderer=dict(mesh="procedural://uv_sphere", material=mat,
                                                          cast_shadows=False))))
    path = directory / f"{name}.yun.scene.json"
    put(path, dict(version="1.0", settings=dict(seed=42), entities=entities))
    return path


def reference(exe, scene, out, patch=None):
    out.mkdir()
    session = Session(exe, str(scene), str(out / "player.log"), *SIZE, hide_window=True)
    try:
        if patch:
            session.call("scene.patch", {"patch": patch})
        session.call("render.capture_aov", dict(width=512, height=288, frames=1, camera_entity="cam",
                                                output_dir=out.as_posix(), aovs=["clay", "lit"]))
        profile = session.call("render.profile_frame", {"frames": 1})
        if profile["validation_errors"] or not profile["validation_layer_active"]:
            raise RuntimeError(f"레퍼런스 캡처 Vulkan 검증 실패: {out / 'player.log'}")
    finally:
        session.close()


def regions(directory):
    with Image.open(directory / "clay.png") as image:
        rgb = image.convert("RGB")
        palette = ["#%02x%02x%02x" % rgb.getpixel((x, 144)) for x in (116, 256, 396)]
        background = "#%02x%02x%02x" % rgb.getpixel((0, 0))
    def area(name, left, top, right, bottom, **colors):
        return dict(name=name, points=[[left, top], [right, top], [right, bottom], [left, bottom]], **colors)

    # One room around all silhouettes keeps position and zoom comparable when the camera moves.
    put(directory / "camera.json", dict(ref="clay.png", areas=[
        area("silhouettes", 8, 45, 504, 255, part=palette, other=[background]),
    ]))
    put(directory / "look.json", dict(ref="lit.png", areas=[
        area(name, x - 36, 108, x + 36, 180)
        for name, x in (("left", 116), ("middle", 256), ("right", 396))
    ]))


def evidence(out, ref, report):
    font_path = Path(os.environ.get("WINDIR", "C:/Windows")) / "Fonts/malgun.ttf"
    font = ImageFont.truetype(str(font_path), 18) if font_path.is_file() else ImageFont.load_default()
    labels = ("목표", "시작", "결과") if font_path.is_file() else ("Target", "Start", "Best")
    sheet = Image.new("RGB", (SIZE[0] * 3, SIZE[1] + 32), "#171d26")
    draw = ImageDraw.Draw(sheet)
    for column, (label, path) in enumerate(zip(labels, (ref, out / "start-lit.png", out / "best-lit.png"))):
        x = SIZE[0] * column
        with Image.open(path) as image:
            sheet.paste(image.convert("RGB"), (x, 32))
        draw.text((x + 12, 3), label, fill="white", font=font)
    sheet.save(out / "comparison.png")

    graph = Image.new("RGB", (960, 400), "#f5f7fb")
    draw = ImageDraw.Draw(graph)
    for tick in range(0, 101, 20):
        y = 350 - tick * 3
        draw.line((56, y, 920, y), fill="#d6deea")
        draw.text((10, y - 9), str(tick), fill="#17283c", font=font)
    rows = report["history"]
    for key, color, y in (("camera", "#0067bd", 10), ("look", "#ac4200", 30)):
        draw.text((64, y), key, fill=color, font=font)
        points = [(56 + i * 864 / max(1, len(rows) - 1), 350 - row["scores"][key] * 3)
                  for i, row in enumerate(rows)]
        draw.line(points, fill=color, width=2)
    draw.text((760, 362), f"{len(rows)} evaluations", fill="#17283c", font=font)
    graph.save(out / "score-curve.png")


def run(exe, folder):
    folder.mkdir(parents=True)
    scene = make_scene(folder, "start", START)
    target_scene = make_scene(folder, "target", TARGET)
    hard_scene = make_scene(folder, "hard-target", TARGET, hard=True)
    target, hard = folder / "target", folder / "hard-target"
    for key, ref_scene in ((target, target_scene), (hard, hard_scene)):
        reference(exe, ref_scene, key)
        regions(key)
    result = {}
    for name, look_ref, options in (
        ("convergence", target, ["--max-evaluations", "220"]),
        ("plateau", hard, ["--max-evaluations", "350"]),
        ("benchmark-100", target, ["--benchmark", "100"]),
    ):
        config = folder / f"{name}.json"
        put(config, dict(scene=str(scene), camera="cam", camera_reference=str(target / "camera.json"),
                         reference=str(look_ref / "look.json"), camera_goal=99.4, look_goal=99.95,
                         parameters=[dict(zip(("name", "entity", "field", "min", "max", "step", "resolution"), axis))
                                     for axis in AXES]))
        out = folder / name
        command = [sys.executable, "-X", "utf8", "-B", str(Path(__file__).with_name("ref_score_optimize.py")),
                   str(config), "--exe", str(exe), "--out", str(out), *options]
        process = subprocess.run(command, check=False,
                                 creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        report = json.loads((out / "optimization.json").read_text(encoding="utf-8"))
        if report["status"] == "error":
            raise RuntimeError(report)
        evidence(out, look_ref / "lit.png", report)
        replay = None
        if name == "convergence":
            replay_dir = out / "replay"
            reference(exe, scene, replay_dir, report["patch"])
            replay_path = replay_dir / "lit.png"
            replay_scores = Target(look_ref / "look.json", score).measure(replay_path)
            with Image.open(replay_path) as fresh, Image.open(out / "best-lit.png") as best:
                delta = np.abs(np.asarray(fresh.convert("RGB"), dtype=np.int16)
                               - np.asarray(best.convert("RGB"), dtype=np.int16))
            replay = dict(path=str(replay_path), score=replay_scores["score"],
                          changed_pixels=int(np.any(delta, axis=2).sum()),
                          max_channel_delta=int(delta.max()), mean_channel_delta=float(delta.mean()))
            if replay_scores["minimum"] < 99.95:
                raise RuntimeError(f"새 세션의 최고점 패치가 수치 게이트에 미달합니다: {replay}")
        result[name] = {
            "exit": process.returncode, "status": report["status"], "captures": report["evaluations"],
            "start": {key: data["score"] for key, data in report["baseline"].items()},
            "best": {key: data["score"] for key, data in report["best"].items()},
            "error": {name: abs(report["parameters"][name] - expected) for name, expected in TARGET.items()},
            "timings_seconds": report["timings_seconds"], "vulkan": report["vulkan"], "stages": report["stages"],
            "llm_calls": report["llm_calls"],
            "replay": replay,
        }
        put(folder / "benchmark-summary.json", result)
    benchmark = result["benchmark-100"]
    if (result["convergence"]["exit"] != 0 or result["plateau"]["exit"] != 3
            or benchmark["captures"] != 100 or benchmark["timings_seconds"]["total_wall"] > 300):
        raise SystemExit("수렴·정체 판정·100회 측정 중 기준을 충족하지 못했습니다.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--exe", type=Path, default=Path(DEFAULT_EXE))
    args = parser.parse_args()
    run(args.exe.resolve(), args.out.resolve())
