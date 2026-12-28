"""꺼짐 비용: 기준 플레이어와 새 플레이어의 물·조명 패스 GPU ms(1080p, 파문 없는 장면)를 번갈아 잰다.

  python -P docs/experiments/interactive_water/tools/off_cost.py <기준 플레이어 exe> <기준 소스 폴더> [장면 json ...]
"""
import importlib.util
import statistics
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("capture", HERE / "capture.py")
capture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(capture)
P2S = capture.REPO / "docs/experiments/prompt_to_scene"
PASSES = ("pbr_water", "pbr_deferred_lighting")

old_exe, old_root = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
scenes = [Path(s).resolve() for s in sys.argv[3:]] or [P2S / "stage3/coast/coast.yun.scene.json", P2S / "scene_d/forest_cabin_d12.yun.scene.json"]
for scene in scenes:
    got = {}
    for turn in range(3):
        for side, exe, cwd in (("base", old_exe, old_root), ("new", capture.EXE, capture.REPO)):
            p = capture.Player(scene, f"cost_{side}", size=(1920, 1080), exe=exe, cwd=cwd, validation=False)
            p.call("render.profile_frame", frames=1, warmup_frames=400)  # laptop clock ramp
            for _ in range(20):
                passes = p.call("render.profile_frame", frames=1, warmup_frames=8)["passes"]
                for name in PASSES:
                    got.setdefault((name, side, turn), []).append(sum(x["gpu_time_ms"] for x in passes if x["pass_name"] == name))
            p.close()
    for name in PASSES:
        print(scene.stem, name, *(f"{side} " + "/".join(f"{statistics.median(got[name, side, t]):.3f}" for t in range(3)) for side in ("base", "new")), flush=True)
