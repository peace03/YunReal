# Writes the measurement inputs of one scene-patch variant (measurement only, no scene data is made):
#   python -P make_variant.py <name> <patch.json | ->
# -> steps/bench_<name>.json (base and variant alternating, mcp_bench.py) and steps/cap_<name>.json
# (wind off, player + review_cam, 48 frames, mcp_run.py in a fresh player) + steps/cmp_<name>.json
# (render.compare_golden against the base capture nw_ref_*).
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
STEPS = os.path.join(HERE, "..", "steps")
S = "docs/experiments/prompt_to_scene/scene_d/forest_cabin_d5.yun.scene.json"
O = "docs/experiments/perf_budget/out"
NOWIND = {"op": "add", "path": "/entities/-", "value": {"id": "flip_no_wind", "components": {"WindSettings": {"enabled": False}}}}


def main():
    name = sys.argv[1]
    patch = json.load(sys.stdin if sys.argv[2] == "-" else open(sys.argv[2], encoding="utf-8"))
    steps = [{"tool": "scene.patch", "args": {"patch": patch}}] if patch else []
    bench = {"frames": 300, "pass_samples": 5, "width": 1920, "height": 1080,
             "variants": [{"name": "base", "scene": S}, {"name": name, "scene": S, "steps": steps}]}
    cap = [{"tool": "scene.patch", "args": {"patch": [NOWIND, *patch]}}]
    cmp = []
    for cam in ("player", "review_cam"):
        cap.append({"tool": "render.capture_aov", "args": {"width": 1920, "height": 1080, "aovs": ["lit"],
                    "output_dir": f"{O}/{name}_{cam}", "frames": 48, "camera_entity": cam}})
        cmp.append({"tool": "render.compare_golden", "args": {"candidate_path": f"{O}/{name}_{cam}/lit.png",
                    "golden_path": f"{O}/nw_ref_{cam}/lit.png", "flip_threshold": 0.05}})
    for stem, obj in (("bench_", bench), ("cap_", cap), ("cmp_", cmp)):
        with open(os.path.join(STEPS, stem + name + ".json"), "w", encoding="utf-8") as f:
            json.dump(obj, f, indent=1)


if __name__ == "__main__":
    main()
