# Item 196 (Phase C3): Upsilon v3 intro / escape vertical slice through `yunreal_player --mcp`.
#   python -P docs/experiments/phase_c3/tools/upsilon_v3_slice.py [--exe <player>] [--out <dir>] [--only slice|views]
# slice: one deterministic play-through driven by samples/upsilon/scripts/slice_route.ts (the
#   character walks; the AI hears real footsteps): intro -> walk to the valve -> turn it (hand drags)
#   -> door B-2 cycles (director wakes, the stalker hears it) -> retreat out of sight -> stalker at the
#   door -> sneak to the terminal -> plug the cable (airlock A-1 cycles) -> run back to the airlock.
#   Per beat: lit capture(s), ai.status, interact.status; a delta save / load round trip mid-escape;
#   physics.stats at the end. Every 10 steps the AI state is sampled into a timeline.
# views: lit + debug_view 1 (Value Check) captures and level.sightline for the v3 viewpoints, then
#   gaze metrics (phase_c2 gaze_check.metrics).
# Raw PNGs go to --out (outside the work tree); JSON goes to docs/experiments/phase_c3/results.
import argparse
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "scripts"))
sys.path.insert(0, os.path.join(REPO, "docs", "experiments", "phase_c2", "tools"))
from perf_gate import Player  # noqa: E402

UPS = os.path.join(REPO, "samples", "upsilon")
SCENE = os.path.join(UPS, "upsilon_v3.yun.scene.json")
RESULTS = os.path.join(REPO, "docs", "experiments", "phase_c3", "results")
PAIRS = [
    {"label": "entry -> door B-2", "from": "ViewEntry", "target": "DoorB2", "min_visible": 0.2},
    {"label": "door approach -> valve", "from": "ViewDoorApproach", "target": "ValveWheel"},
    {"label": "terminal room -> terminal", "from": "ViewTerminalRoom", "target": "TerminalScreen"},
    {"label": "airlock view -> airlock A-1", "from": "ViewAirlock", "target": "DoorA1", "min_visible": 0.2},
    {"label": "airlock view -> airlock lamp", "from": "ViewAirlock", "target": "AirlockLampLocked",
     "min_occupancy": 0.00002},
]


class Session:
    def __init__(self, exe, out, validation=True):
        self.out = out
        self.pl = Player(exe, REPO, SCENE, 1920, 1080, validation, os.path.join(out, "player_stderr.log"))
        with open(SCENE, encoding="utf-8") as f:
            self.ids = [e["id"] for e in json.load(f)["entities"]]
        self.pl.call("scene.load", {"scene_path": SCENE})
        self.timeline = []
        self.step_no = 0

    def call(self, tool, args=None):
        return json.loads(self.pl.call(tool, args or {}))

    def patch(self, ops):
        for op in ops:
            eid, rest = op.pop("entity"), op.pop("rel")
            op["path"] = f"/entities/{self.ids.index(eid)}/components/{rest}"
        self.pl.call("scene.patch", {"patch": ops})

    def cap(self, tag, cam="", frames=12):
        args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": frames,
                "output_dir": os.path.join(self.out, tag)}
        if cam:
            args["camera_entity"] = cam
        return self.call("render.capture_aov", args)

    def ai(self, take_events=True):
        return self.call("ai.status", {"take_events": take_events})

    def step(self, n, until=None, every=10):
        """Steps n frames in chunks, sampling the AI; stops early when until(status) is true."""
        done = 0
        st = None
        while done < n:
            k = min(every, n - done)
            self.pl.call("sim.step", {"steps": k})
            done += k
            self.step_no += k
            st = self.ai()
            s0 = st["stalkers"][0] if st["stalkers"] else {}
            self.timeline.append({"step": self.step_no, "phase": st["director_phase"], "tension": round(st["tension"], 3),
                                  "state": s0.get("state"), "pos": [round(v, 2) for v in s0.get("position", [0, 0, 0])],
                                  "heard_db": round(s0.get("last_heard_db", 0), 1), "awareness": round(s0.get("awareness", 0), 2),
                                  "player": [round(v, 2) for v in st.get("player", [0, 0, 0])],
                                  "events": [f"{e['kind']}:{e['detail']}" for e in st["events"]]})
            if until and until(st):
                break
        return st

    def route(self, legs, end_yaw=None, end_pitch=0.0):
        props = {"route": legs, "endPitch": end_pitch}
        if end_yaw is not None:
            props["endYaw"] = end_yaw
        self.patch([{"op": "replace", "entity": "Player", "rel": "ScriptComponent/props_json", "value": json.dumps(props)}])

    def player_pos(self):
        return self.call("ai.status", {"take_events": False}).get("player")

    def close(self):
        self.pl.close()


def stalker(st):
    return st["stalkers"][0] if st["stalkers"] else {}


def run_slice(a, log):
    s = Session(a.exe, a.out)
    beats = []

    def beat(name, st, caps):
        k = stalker(st)
        beats.append({"beat": name, "step": s.step_no, "director": st["director_phase"], "tension": st["tension"],
                      "stalker_state": k.get("state"), "stalker_pos": k.get("position"),
                      "last_heard_db": k.get("last_heard_db"), "heard": k.get("heard"), "catches": k.get("catches"),
                      "captures": caps})
        print(f"[{s.step_no:5d}] {name:24s} director={st['director_phase']:8s} stalker={k.get('state')} "
              f"pos={[round(v, 1) for v in k.get('position', [])]}")

    try:
        s.patch([{"op": "replace", "entity": "Player", "rel": "ScriptComponent/module_path", "value": "scripts/slice_route.ts"},
                 {"op": "replace", "entity": "Player", "rel": "ScriptComponent/props_json", "value": json.dumps({"route": []})}])
        st = s.step(60)
        s.cap("s1_intro")
        beat("1 intro", st, ["s1_intro"])

        # Walk to the valve (walk speed), face the wheel.
        s.route([[0.0, -6.5, 1.4], [-0.45, -8.25, 1.0]], end_yaw=64.0, end_pitch=-24.0)
        st = s.step(900, until=None)
        s.cap("s2_valve")
        beat("2 at valve", st, ["s2_valve"])
        # Turn the valve with hand drags (as in phase_c2 fp): the door B-2 trigger.
        s.call("interact.input", {"steps": 1, "grab_held": True, "grab_pressed": True})
        turned = 0
        for i in range(240):
            ang = i * 0.11
            r = s.call("interact.input", {"steps": 1, "grab_held": True, "drag_dx": 9.0 * math.cos(ang),
                                          "drag_dy": 9.0 * math.sin(ang)})
            turned += 1
            if any(m["entity"] == "ValveWheel" and m["done"] for m in r.get("interactables", [])):
                break
        s.call("interact.input", {"steps": 1, "grab_held": False})
        s.step_no += turned + 2
        log["valve_turn_steps"] = turned

        # Retreat beyond sight range (9 m) before the leaves part (~5.5 s), walking, then face the door.
        # Walk while the leaves still muffle it, then sneak (38 dB: inaudible beyond ~2.5 m).
        s.route([[0.9, -1.5, 1.9], [0.9, 3.3, 0.9]], end_yaw=0.0)
        st = s.step(60)
        s.cap("s2_door_cycle", "ViewDoorApproach")
        beat("2 door cycling", st, ["s2_door_cycle"])
        st = s.step(1200, until=lambda st: stalker(st).get("position", [0, 0, -99])[2] > -10.2)
        beat("3 stalker at door", st, [])
        st = s.step(90)
        s.cap("s3_stalker_door", "ViewDoorApproach")
        s.cap("s3_stalker_far")
        beat("3 stalker investigates", st, ["s3_stalker_door", "s3_stalker_far"])
        # Wait for a window: the director's relax (it pulls the stalker away, sight cannot start a
        # chase) or, failing that, the stalker back on its loop at the far end of the machine room.
        st = s.step(3600, until=lambda st: st["director_phase"] == "relax")
        if st["director_phase"] != "relax":
            st = s.step(1800, until=lambda st: stalker(st).get("state") == "patrol" and
                        stalker(st).get("position", [0, 0, 0])[2] < -15.5)
        beat("3 window", st, [])

        # Sneak through the machine room to the terminal.
        # Cross the machine room on the far side of the pump housing from the stalker.
        side = 1.0 if stalker(st).get("position", [0, 0, 0])[0] < 0.0 else -1.0
        log["sneak_side"] = side
        s.route([[0.9, -6.0, 0.9], [0.0, -9.0, 0.9], [1.25 * side, -12.0, 0.9], [1.25 * side, -16.0, 0.9],
                 [0.0, -18.2, 0.9], [-0.2, -22.4, 0.9]], end_yaw=0.0, end_pitch=-10.0)
        shot_machine = False
        for _ in range(60):
            st = s.step(60)
            k = stalker(st)
            if not shot_machine and k.get("state") in ("chase", "investigate", "search", "patrol"):
                pz = s.timeline[-1]["pos"][2]
                if -18.0 < pz < -10.5:
                    s.cap("s4_machine_room", "ViewMachineRoom")
                    beat("4 stalker in machine room", st, ["s4_machine_room"])
                    shot_machine = True
            if s.timeline[-1]["player"][2] < -22.0:
                break
        beat("4 at terminal", st, [])

        # Plug the cable (snap: move the plug into the socket radius); airlock A-1 cycles.
        s.patch([{"op": "replace", "entity": "CablePlug", "rel": "Transform/position", "value": [0.42, 0.95, -23.14]}])
        st = s.step(90)
        s.cap("s4_terminal", "ViewTerminalRoom")
        beat("4 cable plugged", st, ["s4_terminal"])
        log["interact_after_plug"] = s.call("interact.status")
        # The airlock cycle is loud: let the stalker check it, give up and walk back to its loop, then run
        # when it is at the far end.
        st = s.step(4800, until=lambda st: st["director_phase"] == "relax" and stalker(st).get("state") == "retreat")
        beat("5 window", st, [])

        # Escape: run back to the airlock (loud footsteps).
        side = 1.0 if stalker(st).get("position", [0, 0, 0])[0] < 0.0 else -1.0
        escape = [[0.0, -18.2, 3.0], [1.25 * side, -16.0, 3.0], [1.25 * side, -12.2, 3.0], [0.0, -9.0, 3.0],
                  [0.0, 2.0, 3.0], [0.0, 6.2, 2.0]]
        s.route(escape, end_yaw=0.0)  # in the bay: look back down the corridor
        st = s.step(240)
        beat("5 escape run", st, [])
        # Delta save round trip mid-escape: the AI live fields come back with the scene.
        log["ai_before_reload"] = s.ai(False)  # cost history of the whole run so far (reload resets it)
        delta_path = os.path.join(a.out, "slice_escape.delta.json")
        saved = s.call("scene.save_delta", {"path": delta_path})
        before = stalker(s.ai(False))
        s.pl.call("sim.step", {"steps": 30})
        loaded = s.call("scene.load_delta", {"path": delta_path})
        after = stalker(s.ai(False))
        s.route(escape[3:], end_yaw=0.0)  # the reload restarts the walker script: resume the run
        log["delta_roundtrip"] = {"save": saved, "load": loaded, "stalker_before": before, "stalker_after_load": after}
        st = s.step(420, until=lambda st: st["player"][2] > 1.0)
        s.cap("s5_escape_back", "ViewEntry")
        s.cap("s5_airlock_open", "ViewAirlock")
        beat("5 corridor", st, ["s5_escape_back", "s5_airlock_open"])
        st = s.step(600, until=lambda st: st["player"][2] > 5.0)
        beat("6 airlock", st, [])
        st = s.step(300)
        s.cap("s6_airlock_lookback")
        beat("6 end", st, ["s6_airlock_lookback"])
        log["ai_end"] = st
        log["physics_end"] = s.call("physics.stats")
        log["interact_end"] = s.call("interact.status")
    finally:
        s.close()
    log["beats"] = beats
    log["timeline"] = s.timeline


def run_views(a, log):
    s = Session(a.exe, a.out)
    try:
        s.patch([{"op": "remove", "entity": "Player", "rel": "ScriptComponent"}])
        s.pl.call("sim.step", {"steps": 60})
        cams = ("ViewEntry", "ViewDoorApproach", "ViewMachineRoom", "ViewTerminalRoom", "ViewAirlock")
        for cam in cams:
            s.cap(f"v3_{cam}", cam)
        log["sightline"] = s.call("level.sightline", {"pairs": PAIRS})
        s.patch([{"op": "add", "entity": "Systems", "rel": "PostProcessVolume/debug_view", "value": 1}])
        s.pl.call("sim.step", {"steps": 2})
        for cam in cams:
            s.cap(f"v3_{cam}_dv1", cam)
    finally:
        s.close()
    from gaze_check import find_png, metrics  # noqa: E402 (phase_c2 tool)
    gaze = {}
    for r in log["sightline"]["results"]:
        png = find_png(a.out, f"v3_{r['from']}")
        if not png or not r.get("in_frustum"):
            gaze[r["label"]] = {"error": "no capture or off screen"}
            continue
        m = metrics(png, r["screen_rect"])
        m.update({"visible_fraction": r["visible_fraction"], "occupancy": r["screen_occupancy"], "framing": r["framing"]})
        gaze[r["label"]] = m
    log["gaze"] = gaze


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player",
                                                  "yunreal_player.exe"))
    ap.add_argument("--out", default=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_c3_shots", "raw"))
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    os.makedirs(RESULTS, exist_ok=True)
    if a.only in ("", "slice"):
        log = {}
        run_slice(a, log)
        with open(os.path.join(RESULTS, "upsilon_v3_slice.json"), "w", encoding="utf-8") as f:
            json.dump(log, f, indent=1, default=float)
    if a.only in ("", "views"):
        log = {}
        run_views(a, log)
        with open(os.path.join(RESULTS, "upsilon_v3_views.json"), "w", encoding="utf-8") as f:
            json.dump(log, f, indent=1, default=float)


if __name__ == "__main__":
    main()
