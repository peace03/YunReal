# Item 195 (Phase C2): Upsilon v1 / v2 captures, gaze debug views and the pressure-door sequence
# through `yunreal_player --mcp`.
#   python -P docs/experiments/phase_c2/tools/upsilon_v2_shots.py [--exe <player>] [--out <dir>]
# For each viewpoint: lit capture (+ debug_view 1 / 2 / 3 on the key views) and level.sightline with
# the target's screen rectangle (gaze_check.py turns them into contrast numbers). Then the door:
# command "open" and frames through equalizing (steam, amber) -> unlocking -> opening -> open, the
# terminal before / after, and interact.status machine stats (cables, doors, CPU ms).
# Raw PNGs go to --out (outside the work tree); JSON goes to docs/experiments/phase_c2/results.
import argparse
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "scripts"))
from perf_gate import Player  # noqa: E402

UPS = os.path.join(REPO, "samples", "upsilon")
RESULTS = os.path.join(REPO, "docs", "experiments", "phase_c2", "results")
V1_PAIRS = [
    {"label": "entry -> door", "from": "ViewEntry", "target": "BulkheadDoor", "look_at": False},
    {"label": "door approach -> door", "from": "ViewDoorApproach", "target": "BulkheadDoor"},
    {"label": "terminal room -> terminal", "from": "ViewTerminalRoom", "target": "TerminalScreen"},
]
V2_PAIRS = [
    # DoorB2 bounds cover the frame opening; the leaves are separate bodies and count as blockers, so
    # the frame pairs need 20 % (the leaf pair below checks the door itself).
    {"label": "entry -> door", "from": "ViewEntry", "target": "DoorB2", "min_visible": 0.2},
    {"label": "entry -> status lamp", "from": "ViewEntry", "target": "LampLocked", "min_occupancy": 0.00002},
    {"label": "door approach -> door", "from": "ViewDoorApproach", "target": "DoorB2", "min_visible": 0.2},
    {"label": "door approach -> valve", "from": "ViewDoorApproach", "target": "ValveWheel"},
    {"label": "valve view -> valve", "from": "ViewValve", "target": "ValveWheel"},
    {"label": "terminal room -> terminal", "from": "ViewTerminalRoom", "target": "TerminalScreen"},
    {"label": "entry -> leaf (visibility)", "from": "ViewEntry", "target": "LeafA", "min_visible": 0.5},
    {"label": "door approach -> terminal (route)", "from": "ViewDoorApproach", "target": "TerminalScreen",
     "min_occupancy": 0.0003},
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player",
                                                  "yunreal_player.exe"))
    ap.add_argument("--out", default=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_c2_shots", "raw"))
    ap.add_argument("--only", default="", help="v1 | v2 | door | fp (empty = all)")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    os.makedirs(RESULTS, exist_ok=True)
    log = {}

    def session(scene_file, body):
        scene = os.path.join(UPS, scene_file)
        pl = Player(a.exe, REPO, scene, 1920, 1080, True, os.path.join(a.out, "player_stderr.log"))
        try:
            pl.call("scene.load", {"scene_path": scene})
            pl.call("sim.step", {"steps": 60})
            body(pl, scene)
        finally:
            pl.close()

    def cap(pl, tag, cam="", frames=24):
        args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": frames, "output_dir": os.path.join(a.out, tag)}
        if cam:
            args["camera_entity"] = cam
        return json.loads(pl.call("render.capture_aov", args))

    def entity_index(scene, eid):
        with open(scene, encoding="utf-8") as f:
            return [e["id"] for e in json.load(f)["entities"]].index(eid)

    def set_debug_view(pl, scene, v):
        i = entity_index(scene, "Systems")
        pl.call("scene.patch", {"patch": [{"op": "add", "path": f"/entities/{i}/components/PostProcessVolume/debug_view",
                                           "value": v}]})
        pl.call("sim.step", {"steps": 2})

    def views(pl, scene, prefix, cams, pairs, debug_cams):
        for cam in cams:
            log[f"{prefix}_cap_{cam}"] = cap(pl, f"{prefix}_{cam}", cam)
        log[f"{prefix}_sightline"] = json.loads(pl.call("level.sightline", {"pairs": pairs}))
        for v in (1, 2, 3):
            set_debug_view(pl, scene, v)
            for cam in debug_cams:
                cap(pl, f"{prefix}_{cam}_dv{v}", cam, frames=12)
        set_debug_view(pl, scene, 0)

    if a.only in ("", "v1"):
        session("upsilon_core.yun.scene.json",
                lambda pl, s: views(pl, s, "v1", ("ViewEntry", "ViewDoorApproach", "ViewTerminalRoom"), V1_PAIRS,
                                    ("ViewEntry",)))

    def v2(pl, scene):
        views(pl, scene, "v2", ("ViewEntry", "ViewDoorApproach", "ViewValve", "ViewMachineRoom", "ViewTerminalRoom"),
              V2_PAIRS, ("ViewEntry", "ViewDoorApproach", "ViewTerminalRoom"))
        log["v2_status_closed"] = json.loads(pl.call("interact.status", {}))
        log["v2_physics_closed"] = json.loads(pl.call("physics.stats", {}))

    if a.only in ("", "v2"):
        session("upsilon_v2.yun.scene.json", v2)

    def door(pl, scene):
        # Command the door open (the valve trigger does the same) and film the sequence.
        di = entity_index(scene, "DoorB2")
        pl.call("scene.patch", {"patch": [{"op": "add", "path": f"/entities/{di}/components/PressureDoor/command",
                                           "value": "open"}]})
        frames = {"t0_equalizing": 30, "t1_steam": 60, "t2_unlocking": 75, "t3_opening": 70, "t4_open": 150}
        states = []
        for tag, steps in frames.items():
            pl.call("sim.step", {"steps": steps})
            st = json.loads(pl.call("interact.status", {}))
            m = st.get("machines", {})
            states.append({"tag": tag, "doors": m.get("pressure_doors"), "machines_ms": m.get("machines_ms"),
                           "cables_ms": m.get("cables_ms")})
            cap(pl, f"door_{tag}", "ViewDoorApproach", frames=6)
        log["door_states"] = states
        cap(pl, "door_terminal_after", "ViewTerminalRoom", frames=6)
        log["door_sightline_open"] = json.loads(pl.call("level.sightline", {"pairs": [
            {"label": "door approach -> terminal (route)", "from": "ViewDoorApproach", "target": "TerminalScreen",
             "min_occupancy": 0.0003}]}))
        log["door_status_end"] = json.loads(pl.call("interact.status", {}))
        log["door_physics_end"] = json.loads(pl.call("physics.stats", {}))

    if a.only in ("", "door"):
        session("upsilon_v2.yun.scene.json", door)

    def fp(pl, scene):
        # First person at the valve: grab it (hand IK + HUD state), turn it 1.25 turns with mouse drags
        # (the valve is the door trigger), then watch the sequence start.
        pi = entity_index(scene, "Player")
        # Headless runs feed the walker script no mouse, and it owns the view: drop it and aim the camera directly.
        pl.call("scene.patch", {"patch": [
            {"op": "remove", "path": f"/entities/{pi}/components/ScriptComponent"},
            {"op": "replace", "path": f"/entities/{pi}/components/Transform/position", "value": [-0.45, 1.6, -8.25]},
            {"op": "add", "path": f"/entities/{pi}/components/Transform/rotation_euler_deg", "value": [-24.0, 64.0, 0.0]}]})
        pl.call("sim.step", {"steps": 10})
        log["fp_status_before"] = json.loads(pl.call("interact.status", {}))
        cap(pl, "fp_0_aim", frames=8)
        st = json.loads(pl.call("interact.input", {"steps": 1, "grab_held": True, "grab_pressed": True}))
        log["fp_status_grab"] = st
        turns = []
        for i in range(240):
            # Circle the hand around the hub: a steady rotating drag direction.
            ang = i * 0.11
            st = json.loads(pl.call("interact.input", {"steps": 1, "grab_held": True,
                                                        "drag_dx": 9.0 * math.cos(ang), "drag_dy": 9.0 * math.sin(ang)}))
            turns.append(next((m["value"] for m in st.get("interactables", []) if m["entity"] == "ValveWheel"), None))
            if i == 60:
                cap(pl, "fp_1_turning", frames=6)
        log["fp_status_turned"] = st
        log["fp_turns_trace"] = turns[::10]
        cap(pl, "fp_2_turned", frames=6)
        json.loads(pl.call("interact.input", {"steps": 1, "grab_held": False}))
        pl.call("sim.step", {"steps": 150})
        log["fp_status_after"] = json.loads(pl.call("interact.status", {}))
        cap(pl, "fp_3_door_reacts", frames=6)

    if a.only in ("", "fp"):
        session("upsilon_v2.yun.scene.json", fp)

    for k, v in log.items():
        if "sightline" in k or k.startswith(("door_", "fp_")) or "status" in k or "physics" in k:
            with open(os.path.join(RESULTS, f"upsilon_{k}.json"), "w", encoding="utf-8") as f:
                json.dump(v, f, indent=1)


if __name__ == "__main__":
    main()
