"""Measure legacy and camera-only depth-corrected impostors in the same forest."""

import argparse
from contextlib import contextmanager
import json
import math
import os
from pathlib import Path
from runpy import run_path
import tempfile

from PIL import Image, ImageDraw, ImageFont


ROOT = Path(__file__).resolve().parents[3]
MODES = ("mesh", "legacy", "pdo")
SIZE = (1920, 1080)


def near_scenes(scenes, baker):
    result = {}
    for mode, scene in scenes.items():
        doc = json.loads(scene.read_text(encoding="utf-8"))
        ground = doc["entities"][1]["components"]
        origin = ground["Transform"]["position"]
        tree = ground["FoliageField"]["species"][0]["placements"][798]
        x, z = (origin[i] + tree["position"][i] for i in (0, 2))
        distance, height = 60.5, 8.5
        horizontal = math.sqrt(distance**2 - height**2)
        pitch = math.degrees(math.atan2(4.9 - height, horizontal))
        for key, yaw in (("near_a", -9), ("near_b", 9)):
            angle = math.radians(yaw)
            doc["entities"].append(baker.entity(
                key,
                Transform={"position": [x + horizontal * math.sin(angle), height, z + horizontal * math.cos(angle)],
                           "rotation_euler_deg": [pitch, yaw, 0]},
                Camera={"fov_deg": 17, "near_plane": 0.1, "far_plane": 1200},
            ))
        result[mode] = scene.with_name(f"near_{mode}.yun.scene.json")
        result[mode].write_text(json.dumps(doc), encoding="utf-8")
    return result


@contextmanager
def open_player(player_class, exe, scene, mode, validation, log):
    os.environ["YR_IMPOSTOR_PDO"] = str(int(mode == "pdo"))
    player = player_class(str(exe), str(ROOT), str(scene), *SIZE, validation, log)
    try:
        player.call("scene.prewarm", {"frames": 2})
        yield player
    except Exception:
        print(log.read_text(encoding="utf-8", errors="replace")[-4000:], flush=True)
        raise
    finally:
        player.close()


def profile(player, frames, warmup, camera=""):
    return json.loads(player.call("render.profile_frame", {
        "frames": frames, "warmup_frames": warmup, "camera_entity": camera,
    }))


def validate_profile(row, mode):
    assert (row["render_width"], row["render_height"]) == SIZE, row["quality"]
    foliage = row["foliage"]
    assert foliage["valid"] and foliage["visible_instances"], foliage
    assert (mode != "mesh") == bool(foliage["impostor_instances"]), foliage


def measure(exe, scenes, player_class, gpu_background, out, temp):
    runs = {mode: [] for mode in MODES}
    for rotation in range(3):
        for mode in MODES[rotation:] + MODES[:rotation]:
            background = gpu_background()
            with open_player(player_class, exe, scenes[mode], mode, False, temp / f"{mode}.log") as player:
                row = profile(player, 300, 600)
                validate_profile(row, mode)
                assert row["frames_sampled"] == 300 and row["warmup_frames"] == 600
                row["gpu_background_pct"] = background
                row["pass_samples"] = [
                    {gpu_pass["pass_name"]: gpu_pass["gpu_time_ms"] for gpu_pass in profile(player, 1, 0)["passes"]}
                    for _ in range(7)
                ]
                runs[mode].append(row)
            print(f"{mode} run {rotation + 1}: p50 {row['p50_ms']:.3f}, p99 {row['p99_ms']:.3f}", flush=True)
    (out / "pdo_comparison_profile.json").write_text(json.dumps(runs, indent=2) + "\n", encoding="utf-8")


def capture(exe, scenes, player_class, out, temp):
    for mode in MODES:
        with open_player(player_class, exe, scenes[mode], mode, True, temp / f"{mode}_near.log") as player:
            for camera in ("near_a", "near_b"):
                view = temp / mode / camera
                player.call("render.capture_aov", {
                    "width": SIZE[0], "height": SIZE[1], "aovs": ["lit"],
                    "output_dir": str(view), "frames": 32, "camera_entity": camera,
                })
                row = profile(player, 1, 0, camera)
                validate_profile(row, mode)
                assert row["validation_layer_active"] and not row["validation_errors"], row["validation_errors"]

    canvas = Image.new("RGB", (2160, 1920), "#20272d")
    draw = ImageDraw.Draw(canvas)
    font_path = Path(os.environ.get("WINDIR", "")) / "Fonts/malgun.ttf"
    font = ImageFont.truetype(str(font_path), 23) if font_path.is_file() else None
    labels = ("LOD1 메시", "기존 임포스터", "카메라 PDO") if font else ("LOD1", "Legacy Impostor", "Camera PDO")
    rows = (
        ("near_a", (440, 105, 1480, 1005), "시점 A · 전환점 직후", "View A"),
        ("near_a", (580, 644, 1340, 1034), "시점 A · 줄기와 지면 그림자 확대", "View A contact"),
        ("near_b", (440, 105, 1480, 1005), "시점 B · 같은 나무를 옆에서 관찰", "View B"),
    )
    y = 38
    for column, label in enumerate(labels):
        draw.text((column * 720 + 16, 5), label, fill="white", font=font)
    for camera, box, title, fallback in rows:
        draw.text((16, y + 3), title if font else fallback, fill="white", font=font)
        y += 38
        for column, mode in enumerate(MODES):
            with Image.open(temp / mode / camera / "lit.png") as source:
                detail = source.convert("RGB").crop(box)
                height = round(716 * detail.height / detail.width)
                canvas.paste(detail.resize((716, height), Image.Resampling.LANCZOS), (column * 720 + 2, y))
        y += height + 6
    canvas.crop((0, 0, canvas.width, y)).save(out / "forest_pdo_transition.png")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--player", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    out, exe = args.out.resolve(), args.player.resolve()
    out.mkdir(parents=True, exist_ok=True)
    os.environ.pop("YR_IMPOSTOR_GRID", None)
    os.environ.pop("YR_IMPOSTOR_BAKE_DIR", None)
    forest = run_path(str(ROOT / "docs/experiments/octahedral_impostor/compare_forest.py"))
    baker = forest["load_script"]("impostor_bake", "tools/impostor/bake.py")
    perf = run_path(str(ROOT / "scripts/perf_gate.py"))
    with tempfile.TemporaryDirectory(prefix="pdo-forest-", dir=out) as folder:
        temp = Path(folder)
        original, _ = forest["cases"](temp, baker)
        scenes = {"mesh": original["mesh"], "legacy": original["impostor"], "pdo": original["impostor"]}
        measure(exe, scenes, perf["Player"], perf["gpu_background"], out, temp)
        capture(exe, near_scenes(scenes, baker), perf["Player"], out, temp)


if __name__ == "__main__":
    main()
