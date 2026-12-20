# Item 194 (Phase C1): Upsilon greybox captures + sightline JSON through `yunreal_player --mcp`.
#   python -P docs/experiments/phase_c1/tools/upsilon_shots.py [--exe <player>] [--out <dir>]
# Captures (1920x1080 lit) from the sightline viewpoints, then walks the player to the bulkhead,
# grabs the door with interact.input and pushes it open (first-person frames during the drag), and
# re-runs level.sightline with the door open. Raw PNGs go to --out (outside the work tree); the
# JSON goes to docs/experiments/phase_c1/results.
import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "scripts"))
from perf_gate import Player  # noqa: E402

SCENE = os.path.join(REPO, "samples", "upsilon", "upsilon_core.yun.scene.json")
RESULTS = os.path.join(REPO, "docs", "experiments", "phase_c1", "results")
ROUTE = {"pairs": [
    {"label": "entry -> bulkhead door", "from": "ViewEntry", "target": "BulkheadDoor", "min_visible": 0.6},
    {"label": "door approach -> terminal", "from": "ViewDoorApproach", "target": "Terminal", "min_visible": 0.3,
     "min_occupancy": 0.001},
    {"label": "valve room -> valve wheel", "from": "ViewValveRoom", "target": "ValveWheel", "look_at": True,
     "min_visible": 0.6},
    {"label": "terminal room -> terminal", "from": "ViewTerminalRoom", "target": "Terminal", "min_visible": 0.6}]}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player",
                                                  "yunreal_player.exe"))
    ap.add_argument("--out", default=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_c1_shots", "raw"))
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    os.makedirs(RESULTS, exist_ok=True)
    pl = Player(a.exe, REPO, SCENE, 1920, 1080, True, os.path.join(a.out, "player_stderr.log"))
    log = {}
    try:
        pl.call("scene.load", {"scene_path": SCENE})
        pl.call("sim.step", {"steps": 30})

        def cap(tag, cam="", frames=24):
            args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": frames,
                    "output_dir": os.path.join(a.out, tag)}
            if cam:
                args["camera_entity"] = cam
            return json.loads(pl.call("render.capture_aov", args))

        for cam in ("ViewEntry", "ViewDoorApproach", "ViewValveRoom", "ViewTerminalRoom"):
            log[f"cap_{cam}"] = cap(f"closed_{cam}", cam)
        log["sightline_closed"] = json.loads(pl.call("level.sightline", ROUTE))
        # Walk up to the bulkhead (teleport the character), grab the door and push it open.
        with open(SCENE, encoding="utf-8") as f:
            ids = [e["id"] for e in json.load(f)["entities"]]
        pi = ids.index("Player")
        pl.call("scene.patch", {"patch": [{"op": "replace", "path": f"/entities/{pi}/components/Transform/position",
                                           "value": [0.0, 1.6, -8.9]}]})
        pl.call("sim.step", {"steps": 5})
        log["status_at_door"] = json.loads(pl.call("interact.status", {}))
        log["cap_fp_before"] = cap("fp_0_before")
        events = []

        def inp(**kw):
            st = json.loads(pl.call("interact.input", {"steps": 1, **kw}))
            events.extend(st.get("events", []))
            return st

        inp(grab_held=True, grab_pressed=True)
        for i in range(70):
            dy = -10.0 if i < 30 else 0.0
            dx = -7.0 if 30 <= i < 50 else 0.0
            st = inp(grab_held=True, drag_dx=dx, drag_dy=dy)
            if i == 20:
                log["status_mid_push"] = st
                log["cap_fp_mid"] = cap("fp_1_mid_push", frames=8)
        log["status_pushed"] = st
        log["cap_fp_open"] = cap("fp_2_open", frames=8)
        log["status_released"] = inp(grab_held=False)
        pl.call("sim.step", {"steps": 30})
        log["status_settled"] = json.loads(pl.call("interact.status", {}))
        log["events"] = events
        log["cap_open_ViewDoorApproach"] = cap("open_ViewDoorApproach", "ViewDoorApproach")
        log["sightline_open"] = json.loads(pl.call("level.sightline", ROUTE))
        log["physics_stats"] = json.loads(pl.call("physics.stats", {}))
    finally:
        pl.close()
    for key in ("sightline_closed", "sightline_open"):
        if key in log:
            with open(os.path.join(RESULTS, f"upsilon_{key}.json"), "w", encoding="utf-8") as f:
                json.dump(log[key], f, indent=1)
    with open(os.path.join(RESULTS, "upsilon_session.json"), "w", encoding="utf-8") as f:
        json.dump({k: v for k, v in log.items() if not k.startswith("sightline")}, f, indent=1)


if __name__ == "__main__":
    main()
