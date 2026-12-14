# Summarize steps/walk.json results: per-second player position, step length, distance to the target center.
import json
import math
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
r = json.load(open(os.path.join(ROOT, "out", "walk.results.json"), encoding="utf-8"))
tgt = {"cabin": (6.0, -2.0), "tree": (-11.85, 13.09)}
cur, t = None, 0
for x in r:
    if x["tool"] == "scene.load":
        cur, t = ("cabin" if "cabin" in x["text"] else "tree"), 0
        print("--", cur)
        continue
    t += 1
    d = json.loads(x["text"])["diffs"]
    if not d:
        print(f"{t}s no move")
        continue
    p, q = d[0]["position"], d[0]["prev_position"]
    print(f"{t}s pos=({p[0]:.2f},{p[1]:.2f},{p[2]:.2f}) moved={math.dist((p[0], p[2]), (q[0], q[2])):.2f} m "
          f"to_target_center={math.dist((p[0], p[2]), tgt[cur]):.2f} m")
