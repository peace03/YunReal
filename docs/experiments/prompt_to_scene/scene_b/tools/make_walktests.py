# Walk-test scenes (headless sim.step): the player auto-walks 13 s toward the cabin / the nearest hero
# tree with a collision capsule. yaw 0 = -Z, +yaw = left: direction (-sin y, 0, -cos y).
import json
import math
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
scene = json.load(open(os.path.join(ROOT, "forest_cabin.yun.scene.json"), encoding="utf-8"))
ents = {e["id"]: e for e in scene["entities"]}
px, _, pz = ents["player"]["components"]["Transform"]["position"]
targets = {"cabin": ents["cabin_wood"]["components"]["Transform"]["position"]}
trees = [e for e in scene["entities"] if e["id"].startswith("tree_col_")]
near = min(trees, key=lambda e: math.dist((px, pz), (e["components"]["Transform"]["position"][0],
                                                       e["components"]["Transform"]["position"][2])))
targets["tree"] = near["components"]["Transform"]["position"]
out = {}
for name, (tx, _, tz) in targets.items():
    yaw = math.degrees(math.atan2(-(tx - px), -(tz - pz)))
    s = json.loads(json.dumps(scene))
    pl = next(e for e in s["entities"] if e["id"] == "player")
    pl["components"]["Transform"]["rotation_euler_deg"] = [0.0, yaw, 0.0]
    pl["components"]["ScriptComponent"]["props_json"] = json.dumps({"autoWalkSec": 13})
    json.dump(s, open(os.path.join(ROOT, f"walktest_{name}.yun.scene.json"), "w", encoding="utf-8"), indent=1)
    out[name] = {"yaw_deg": round(yaw, 1), "target_xz": [tx, tz], "dist_m": round(math.dist((px, pz), (tx, tz)), 2),
                 "target_id": near["id"] if name == "tree" else "cabin_wood"}
print(json.dumps({"start_xz": [px, pz], **out}, indent=1))
