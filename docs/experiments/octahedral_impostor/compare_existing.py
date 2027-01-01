"""Compare default-path AOV pixels from the baseline and candidate players."""

import argparse
from pathlib import Path
import json
import os
from runpy import run_path
import tempfile

from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parents[3]


SCENES = (
    "samples/01_pbr_gallery/pbr_spheres.yun.scene.json",
    "samples/fx/fx_showcase.yun.scene.json",
    "samples/audio/sound_cues.yun.scene.json",
    "samples/grass/biome_demo.yun.scene.json",
    "samples/03_vertical_slice/scenes/arena.yun.scene.json",
    "samples/upsilon/upsilon_core.yun.scene.json",
    "samples/upsilon/upsilon_v2.yun.scene.json",
    "samples/upsilon/upsilon_v3.yun.scene.json",
    "samples/upsilon/elevator_deck_a.yun.scene.json",
)


def capture(player_class, exe, root, scene, folder):
    folder.mkdir()
    path = root / scene
    if not path.is_file():
        raise FileNotFoundError(path)
    player = player_class(str(exe), str(root), str(path), 640, 360, True, folder / "player.log")
    try:
        player.call("scene.load", {"scene_path": str(path)})
        player.call("render.capture_aov", {"width": 640, "height": 360, "aovs": ["lit"],
                                          "output_dir": str(folder), "frames": 8})
        profile = json.loads(player.call("render.profile_frame", {"frames": 1, "warmup_frames": 0}))
    finally:
        player.close()
    with Image.open(folder / "lit.png") as image:
        return image.convert("RGB"), profile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", required=True, type=Path)
    parser.add_argument("--baseline-root", required=True, type=Path)
    parser.add_argument("--candidate", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    for name in ("YR_IMPOSTOR_PDO", "YR_IMPOSTOR_GRID", "YR_IMPOSTOR_BAKE_DIR"):
        os.environ.pop(name, None)
    player_class = run_path(str(ROOT / "scripts/perf_gate.py"))["Player"]
    stats = {}
    with tempfile.TemporaryDirectory(prefix="impostor-regression-", dir=args.out.resolve().parent) as temp:
        for index, scene in enumerate(SCENES):
            folder = Path(temp)
            try:
                a, base = capture(player_class, args.baseline.resolve(), args.baseline_root.resolve(),
                                  scene, folder / f"{index}-base")
                b, candidate = capture(player_class, args.candidate.resolve(), ROOT, scene, folder / f"{index}-candidate")
                red, green, blue = ImageChops.difference(a, b).split()
                changed = ImageChops.lighter(ImageChops.lighter(red, green), blue)
                stats[scene] = {
                    "changed_pixels": changed.width * changed.height - changed.histogram()[0],
                    "validation_layer_active": base["validation_layer_active"] and candidate["validation_layer_active"],
                    "validation_errors": base["validation_errors"] + candidate["validation_errors"],
                }
            except (OSError, RuntimeError, ValueError) as error:
                stats[scene] = {"error": str(error)}
            print(scene, stats[scene], flush=True)
    args.out.write_text(json.dumps(stats, indent=2) + "\n", encoding="utf-8")
    if any("error" in row or row["changed_pixels"] or row["validation_errors"] or not row["validation_layer_active"]
           for row in stats.values()):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
