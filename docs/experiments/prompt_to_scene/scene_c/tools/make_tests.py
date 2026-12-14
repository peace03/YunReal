# Walk-test scenes (player auto-walks toward the cabin / a hero tree) and MCP step files for the
# walk, profile and validation runs. python -P tools/make_tests.py
import copy, json, os
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
S = "docs/experiments/prompt_to_scene/scene_c/"
base = json.load(open(os.path.join(ROOT, "forest_cabin_c.yun.scene.json"), encoding="utf-8"))
for name, yaw in (("cabin", -35.8), ("tree", 14.75)):
    sc = copy.deepcopy(base)
    p = sc["entities"][0]["components"]
    p["Transform"]["rotation_euler_deg"] = [0.0, yaw, 0.0]
    p["ScriptComponent"]["props_json"] = json.dumps({"autoWalkSec": 20})
    json.dump(sc, open(os.path.join(ROOT, f"walktest_{name}.yun.scene.json"), "w", encoding="utf-8"), indent=1)
walk = []
for name in ("cabin", "tree"):
    walk.append({"tool": "scene.load", "args": {"scene_path": S + f"walktest_{name}.yun.scene.json"}})
    walk += [{"tool": "sim.step", "args": {"steps": 60}}] + [{"tool": "sim.step", "args": {"steps": 60}} for _ in range(13)]
json.dump(walk, open(os.path.join(ROOT, "steps", "s_walk.json"), "w", encoding="utf-8"), indent=1)
prof = [{"tool": "scene.load", "args": {"scene_path": S + "forest_cabin_c.yun.scene.json"}},
        {"tool": "render.profile_frame", "args": {"frames": 30}},
        {"tool": "render.profile_frame", "args": {"frames": 300}}]
json.dump(prof, open(os.path.join(ROOT, "steps", "s_profile.json"), "w", encoding="utf-8"), indent=1)
print("ok")
