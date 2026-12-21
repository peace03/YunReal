# Item 208 (Phase D1-d): scripted play-through of the original Skyline 42 hostage slice (unit 4207)
# through MCP, the same script for
#   after  = skyline42_d1d (NarrativeDirector + clues, CameraDirector following SN-4, hints, telemetry)
#   before = skyline42_d1d_base (no D1-d components: one fixed designer camera per segment, no hints)
# Per segment SN-4 walks its route (character.drive, sim.step + one rendered frame per 2 steps so
# the camera director and telemetry run every frame), scans (forensics.scan from SN-4, 4.5 m),
# fires the deductions / dialogue (narrative.act) and is captured at 1920x1080 (lit; Value Check
# debug_view 1 of the last frame and every fixed view at the end), with level.sightline from the capture camera to the segment's key object and the
# frame p50 / p99 (render.profile_frame 120 frames). Writes results/slice_<kind>.json, the
# telemetry report (after) and PNGs in out/cap_<kind>/.
#   python -P docs/experiments/phase_d1d/tools/slice_playthrough.py --kind after|before [--fast]
import argparse
import json
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_d1a", "tools"))
from mcp_session import NEW_EXE, REPO, Session  # noqa: E402

D1D = os.path.join(REPO, "docs", "experiments", "phase_d1d")
SCENES = {"after": "samples/skyline42/skyline42_d1d.yun.scene.json",
          "before": "samples/skyline42/skyline42_d1d_base.yun.scene.json"}

SCAN_RANGE_M = 3.0

# name, SN-4 route (feet), fixed "before" view, key object (sightline / gaze), narrative.act ids,
# extra: hint (idle seconds before the capture), reconstruct, dialogue, cutscene.
SEGMENTS = [
    {"name": "foyer", "route": [[-6.9, 0, 1.6]], "view": "ViewFoyer", "key": "EDoorLog", "acts": []},
    {"name": "living", "route": [[-5.0, 0, 2.0], [-3.0, 0, 1.6]], "view": "ViewLiving", "key": "EPhone", "acts": []},
    {"name": "kitchen", "route": [[-2.0, 0, -1.9]], "view": "ViewKitchen", "key": "EInsulin",
     "acts": ["d_motive", "d_weakness", "d_hostage_hurt"]},
    {"name": "study", "route": [[-0.2, 0, -1.45], [2.0, 0, -1.45], [2.2, 0, -0.4], [2.9, 0, -0.2]],
     "view": "ViewStudy", "key": "EPhoto", "acts": ["d_daughter"], "hint": 100.0},
    {"name": "partition", "route": [[2.2, 0, 0.6]], "view": "ViewPartition", "key": "GlassPane",
     "acts": ["r_trajectory"], "reconstruct": True},
    {"name": "terrace", "route": [[2.4, 0, -0.6], [2.3, 0, -2.9], [3.6, 0, -3.2], [3.5, 0, -4.8]],
     "view": "ViewTerrace", "key": "Varga",
     "acts": ["e_terrace_open", "t_greet", "t_empathy", "t_sugar", "t_daughter", "t_ask_mira", "t_reassure_shot"],
     "dialogue": True},
    {"name": "standoff", "route": [], "view": "ViewTerrace", "key": "Mira", "acts": ["end_surrender"],
     "cutscene": True},
]


def entity_index(scene_rel, eid):
    with open(os.path.join(REPO, scene_rel), encoding="utf-8") as f:
        ents = json.load(f)["entities"]
    return next(i for i, e in enumerate(ents) if e["id"] == eid)


class Runner:
    def __init__(self, kind, fast, exe):
        self.kind, self.fast = kind, fast
        self.scene = SCENES[kind]
        self.cap_rel = f"docs/experiments/phase_d1d/out/cap_{kind}"
        os.makedirs(os.path.join(D1D, "out"), exist_ok=True)
        self.s = Session(self.scene, exe=exe, width=1920, height=1080,
                         log=os.path.join(D1D, "out", f"slice_{kind}.log"))
        self.frames = 0
        self.sim_s = 0.0

    def call(self, tool, **a):
        return self.s.call(tool, **a)

    def advance(self, seconds):
        # Two 1/60 s steps per rendered frame (30 rendered frames per simulated second).
        for _ in range(max(1, int(round(seconds * 30)))):
            self.call("sim.step", steps=2)
            self.call("render.profile_frame", frames=1, warmup_frames=0)
            self.frames += 1
            self.sim_s += 2 / 60

    def sn4(self):
        st = self.call("character.status")
        return next(c for c in st["list"] if c["entity"] == "SN4")

    def walk(self, route):
        if not route:
            return 0.0
        self.call("character.drive", entity="SN4", path=route, loop=False, speed_mps=1.3)
        t0 = self.sim_s
        for _ in range(200):  # <= 13 s per segment
            self.advance(1 / 15)
            c = self.sn4()
            p = c["position"]
            if c["state"] in ("idle", "stop") and abs(p[0] - route[-1][0]) < 0.15 and abs(p[2] - route[-1][2]) < 0.15:
                break
        self.advance(0.5)  # stop settles, camera catches up
        return round(self.sim_s - t0, 3)

    def scan(self):
        p = self.sn4()["position"]
        self.call("forensics.scan", active=True, restart=True, origin_camera=False,
                  origin=[p[0], p[1] + 1.0, p[2]], range_m=SCAN_RANGE_M, wave_speed_mps=6.0)
        self.advance(1.2)

    def capture(self, tag, cam):
        out = f"{self.cap_rel}/{tag}"
        args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 6, "output_dir": out, "camera_entity": cam}
        self.call("render.capture_aov", **args)
        src = os.path.join(REPO, out)
        return next(os.path.join(src, f) for f in sorted(os.listdir(src)) if f.endswith(".png"))

    def value_check(self, on):
        i = entity_index(self.scene, "Systems")
        self.call("scene.patch", patch=[{"op": "add", "path": f"/entities/{i}/components/PostProcessVolume/debug_view",
                                         "value": 1 if on else 0}])

    def run(self):
        rows = []
        after = self.kind == "after"
        self.advance(1.0)
        if after:
            self.call("narrative.status")  # drop load events
            self.call("camera.telemetry", reset=True)
            self.advance(0.2)
        for i, seg in enumerate(SEGMENTS):
            t_seg = time.perf_counter()
            cam = "Camera" if after else seg["view"]
            tag = f"{i}_{seg['name']}"
            if after:
                self.call("camera.director", entity="Camera", reset_stats=True)
                self.call("camera.director", entity="Camera", pop_kind="scan")
            row = {"segment": seg["name"], "walk_s": self.walk(seg["route"])}
            if seg.get("hint"):
                # Idle in front of the unsolved clue: the hint escalates (after only) -> capture, then scan.
                if after:
                    st = self.call("narrative.hint", seconds=seg["hint"])
                    self.advance(0.1)  # the highlight follows on the next frame
                    hl = self.call("narrative.status", take_events=False)["highlight"]
                    row["hint"] = {**st["hint"], "highlight": hl}
                    # "Show me" hint camera: a scan shot framing the highlighted clue.
                    if hl:
                        self.call("camera.director", entity="Camera", push="scan", focus=hl)
                    self.advance(1.0)
                else:
                    self.advance(0.3)
                row["png_hint"] = os.path.relpath(self.capture(tag + "_hint", cam), REPO).replace("\\", "/")
                if after:
                    self.call("camera.director", entity="Camera", pop_kind="scan")
                    self.advance(0.8)
            if seg["name"] not in ("terrace", "standoff"):
                self.scan()
            if seg.get("reconstruct"):
                for eid, comp in (("Trajectory", "ForensicOverlay"), ("Reconstruction", "ForensicHologram")):
                    k = entity_index(self.scene, eid)
                    self.call("scene.patch", patch=[{"op": "replace", "path": f"/entities/{k}/components/{comp}/enabled",
                                                     "value": True}])
                self.advance(0.2)
                self.call("forensics.break", entity="GlassPane", defer=True)
                if after:  # scan shot on the reconstruction: broken pane, trajectory, hologram
                    self.call("camera.director", entity="Camera", push="scan", focus="GlassPane")
                self.advance(1.0)
            if seg.get("dialogue"):
                self.call("character.drive", entity="SN4", soft_activation=0.6)
                if after:
                    self.call("camera.director", entity="Camera", push="dialogue", partner="Varga")
                self.advance(1.0)
            if seg.get("cutscene") and after:
                self.call("camera.director", entity="Camera", push="cutscene", shot_entity="ShotStandoff")
                self.advance(1.0)
            if after:
                acts = []
                for a in seg["acts"]:
                    r = self.call("narrative.act", node=a, quiet=True)
                    acts.append({"node": a, "accepted": r["accepted"]})
                    self.advance(0.1)
                row["acts"] = acts
                st = self.call("narrative.status")
                row["narrative"] = {k: st[k] for k in ("fired", "meters", "ending", "state_hash", "hint", "highlight",
                                                       "events", "cpu_ms_max")}
            row["png"] = os.path.relpath(self.capture(tag, cam), REPO).replace("\\", "/")
            row["sightline"] = self.call("level.sightline", **{"from": cam, "target": seg["key"], "width": 1920,
                                                               "height": 1080})
            if after:
                row["camera"] = self.call("camera.status")["cameras"][0]
            if not self.fast:
                prof = self.call("render.profile_frame", frames=120, warmup_frames=10, camera_entity=cam)
                row["perf"] = {k: prof.get(k) for k in ("p50_ms", "p95_ms", "p99_ms", "max_ms", "hitch_count",
                                                        "validation_errors")}
            row["wall_s"] = round(time.perf_counter() - t_seg, 2)
            rows.append(row)
            print(json.dumps({k: row[k] for k in row if k not in ("narrative", "sightline", "camera")})[:400], flush=True)
        report = {"kind": self.kind, "scene": self.scene, "frames": self.frames, "sim_s": round(self.sim_s, 3),
                  "segments": rows, "characters": self.call("character.status")}
        if after:
            report["camera_final"] = self.call("camera.status")
            tele_rel = "docs/experiments/phase_d1d/results/telemetry_slice.json"
            os.makedirs(os.path.join(D1D, "results"), exist_ok=True)
            t = self.call("camera.telemetry", path=tele_rel)
            report["telemetry"] = {k: t[k] for k in t if k not in ("dwell_s", "gaze_s", "route")}
            report["telemetry_path"] = tele_rel
        if not self.fast:
            # Engine Value Check (PostProcessVolume.debug_view 1) of the last frame and of every fixed
            # designer view; scene.patch rebuilds the world, so this runs after the play-through.
            self.value_check(True)
            self.advance(0.2)
            vc = {}
            views = ["Camera"] if after else []
            views += sorted({seg["view"] for seg in SEGMENTS})
            for v in views:
                vc[v] = os.path.relpath(self.capture(f"value_{v}", v), REPO).replace("\\", "/")
            report["value_check"] = vc
        prof = self.call("render.profile_frame", frames=1, warmup_frames=0)
        report["validation_errors"] = prof.get("validation_errors")
        self.s.close()
        return report


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kind", choices=sorted(SCENES), default="after")
    ap.add_argument("--fast", action="store_true", help="no Value Check captures, no perf")
    ap.add_argument("--exe", default=NEW_EXE)
    a = ap.parse_args()
    rep = Runner(a.kind, a.fast, a.exe).run()
    os.makedirs(os.path.join(D1D, "results"), exist_ok=True)
    out = os.path.join(D1D, "results", f"slice_{a.kind}.json")
    with open(out, "w", encoding="utf-8") as f:
        json.dump(rep, f, indent=1)
    print(out)


if __name__ == "__main__":
    main()
