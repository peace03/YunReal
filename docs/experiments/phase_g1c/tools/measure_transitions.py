"""Item 236 measurements through `yunreal_player --mcp` (release build).

  python -P measure_transitions.py --out <results dir> [--shots <dir>] [--mode leak,shots,hitch,prewarm]

leak    elevator A <-> B round trips with the validation layer on: object counts, VRAM (VK_EXT_memory_budget),
        live heap bytes (HeapSummary) and PrivateUsage at the same level after every round trip, least-squares slope per swap.
hitch   the same trips at 1080p without validation: longest frame (simulation step + render) per phase.
shots   door cover, before / shut / after captures from the player camera.
heavy   hitch for two existing production scenes (samples/upsilon <-> samples/skyline42), fade cover;
leak_heavy is the memory run of that pair.
forest / leak_forest: the same with the path D terrain + foliage scene (its generated assets must exist).
prewarm first transition of a process with an empty driver pipeline cache: journal off vs. on.
"""
import argparse
import json
import os
import shutil
import statistics
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts"))
import perf_gate  # noqa: E402

EXE = ROOT / "build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe"
A = ROOT / "samples/upsilon/elevator_deck_a.yun.scene.json"
B = ROOT / "samples/upsilon/elevator_deck_b.yun.scene.json"
LIFT = {"cover": "door", "door": "CarDoor", "arrival_door": "CarDoor", "anchor": "ElevatorCar"}


class Player(perf_gate.Player):
    def __init__(self, log, validation, size=(1920, 1080), extra=()):
        self._extra = list(extra)
        popen = perf_gate.subprocess.Popen
        perf_gate.subprocess.Popen = lambda cmd, **kw: popen(cmd + self._extra, **kw)
        try:
            super().__init__(str(EXE), str(ROOT), str(A), *size, validation, str(log))
        finally:
            perf_gate.subprocess.Popen = popen

    def j(self, tool, **args):
        return json.loads(self.call(tool, args))

    def go(self, scene, **args):
        r = self.j("world.transition", scene_path=str(scene), **{**LIFT, **args})
        if r["status"]["phase"] != "completed":
            raise RuntimeError(r["status"]["error"] or r["status"]["phase"])
        return r


def slope(ys):
    xs = range(len(ys))
    mx, my = statistics.fmean(xs), statistics.fmean(ys)
    return sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sum((x - mx) ** 2 for x in xs)


def trips(log, validation, count, settle=60, pair=(A, B), **args):
    first, second = pair
    p = Player(log, validation)
    p.j("scene.load", scene_path=str(first))
    p.call("render.profile_frame", {"frames": 30, "warmup_frames": 60})  # process start-up is not a transition cost
    p.call("world.persistent", {"progress": {"deck": 1}, "add_items": {"keycard": 2}, "mixer": {"master": 0.8}})
    rows = []
    for _ in range(count):
        there = p.go(second, settle_frames=settle, **args)
        back = p.go(first, settle_frames=settle, **args)
        rows.append((there, back))
    state = p.j("world.persistent")["state"]
    p.close()
    return rows, state


def leak(out, count, **kw):
    rows, state = trips(out / "leak_player.log", True, count, **kw)
    mem = [back["memory"] for _, back in rows]
    last = rows[-1][1]
    keys = ("textures", "buffers", "pipelines", "accel_structs", "models_cached", "textures_cached")
    warm = mem[count // 3:]
    return {
        "swaps": 2 * count, "validation_errors": last["validation_errors"],
        "validation_layer_active": last["validation_layer_active"], "deferred": last["stats"]["deferred"],
        "object_counts_first": {k: mem[0][k] for k in keys}, "object_counts_last": {k: mem[-1][k] for k in keys},
        "vram_mib": [round(m["vram_bytes"] / 2**20, 2) for m in mem],
        "private_mib": [round(m["process_private_bytes"] / 2**20, 2) for m in mem],
        "heap_live_mib": [round(m["heap_live_bytes"] / 2**20, 3) for m in mem],
        "heap_live_slope_kib_per_swap_after_warmup": round(slope([m["heap_live_bytes"] for m in warm]) / 1024 / 2, 2),
        "vram_slope_kib_per_swap_after_warmup": round(slope([m["vram_bytes"] for m in warm]) / 1024 / 2, 2),
        "private_slope_kib_per_swap_after_warmup": round(slope([m["process_private_bytes"] for m in warm]) / 1024 / 2, 2),
        "persistent": state,
    }


def hitch(out, count, **kw):
    rows, _ = trips(out / "hitch_player.log", False, count, **kw)
    result = {}
    for label, part in (("first_round_trip", rows[:1]), ("later", rows[1:])):
        phases = {}
        for pair in part:
            for r in pair:
                for phase, f in r["frame_ms"].items():
                    phases.setdefault(phase, []).append(f)
        result[label] = {k: {"max_ms": round(max(f["max_ms"] for f in v), 2),
                             "median_of_max_ms": round(statistics.median(f["max_ms"] for f in v), 2),
                             "p50_ms": round(statistics.median(f["p50_ms"] for f in v), 2)} for k, v in phases.items()}
    result["swap_cost_ms"] = {k: round(statistics.median(r["stats"][k] for pair in rows for r in pair), 2) for k in
                              ("prepare_ms", "validate_ms", "snapshot_ms", "retire_ms", "activate_ms", "upload_ms_max")}
    result["transition_ms"] = [round(r["status"]["elapsed_ms"]) for pair in rows for r in pair]
    return result


HEAVY = {"pair": (ROOT / "samples/upsilon/upsilon_v2.yun.scene.json", ROOT / "samples/skyline42/skyline42_d1d.yun.scene.json"),
         "cover": "fade", "door": "", "arrival_door": "", "anchor": "", "fade_s": 0.35}


def heavy(out, count):
    return hitch(out, count, **HEAVY)


FOREST = {**HEAVY, "pair": (HEAVY["pair"][0], ROOT / "docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json")}


def shots(out, shot_dir):
    p = Player(out / "shots_player.log", True)
    p.j("scene.load", scene_path=str(A))
    p.call("world.persistent", {"progress": {"deck": 1}})
    files = []

    def shoot(name):
        tmp = Path(tempfile.mkdtemp(prefix="g1c_"))
        p.call("render.capture_aov", {"aovs": ["lit"], "width": 1920, "height": 1080, "output_dir": str(tmp), "frames": 32})
        src = next(tmp.rglob("*lit*.png"))
        shutil.copyfile(src, shot_dir / f"g1c_{name}.png")
        shutil.rmtree(tmp)
        files.append(f"g1c_{name}.png")

    def run(steps):
        p.call("sim.step", {"steps": steps})

    p.go(A, settle_frames=150)  # opens the door of deck A
    shoot("1_deck_a_open")
    p.go(B, settle_frames=0)
    shoot("2_deck_b_arrival_shut")
    run(150)
    shoot("3_deck_b_open")
    p.go(A, settle_frames=0)
    shoot("4_deck_a_arrival_shut")
    run(150)
    shoot("5_deck_a_open_again")
    st = p.j("world.transition_status")
    p.close()
    return {"files": files, "validation_errors": st["validation_errors"]}


def prewarm(out):
    """deck A -> the probe GI / many lights lab: the target needs ray query pipelines deck A never made."""
    lab = json.loads((ROOT / "docs/experiments/lighting_2026/scenes/lighting_lab.yun.scene.json").read_text(encoding="utf-8"))
    for e in lab["entities"]:
        if "PostProcessVolume" in e["components"]:
            e["components"]["PostProcessVolume"] |= {"probe_gi_enabled": True, "many_lights_enabled": True}
    result = {}
    cache = Path(tempfile.mkdtemp(prefix="g1c_cache_"))
    target = cache / "lab" / "lab.yun.scene.json"
    target.parent.mkdir()
    target.write_text(json.dumps(lab), encoding="utf-8")
    env = {"YR_PIPELINE_CACHE_DIR": str(cache), "__GL_SHADER_DISK_CACHE": "0"}  # no engine cache, no NVIDIA driver cache
    old = {k: os.environ.get(k) for k in env}
    os.environ.update(env)
    fade = {"cover": "fade", "door": "", "arrival_door": "", "anchor": "", "settle_frames": 30}
    try:
        def once(name, extra):
            p = Player(out / f"prewarm_{name}.log", False, extra=["--rt-gi", *extra])
            p.j("scene.load", scene_path=str(A))
            p.call("render.profile_frame", {"frames": 30, "warmup_frames": 30})
            r = p.go(target, **fade)
            p.close()
            result.setdefault(name, []).append({
                "longest_frame_ms": {k: round(v["max_ms"], 2) for k, v in r["frame_ms"].items()},
                "transition_ms": round(r["status"]["elapsed_ms"]), "prewarm": r["stats"]["compute_prewarm"]})

        def forget(pattern):
            for f in cache.glob(pattern):
                f.unlink()
        once("record", ["--compute-prewarm"])
        for _ in range(3):  # a driver update drops the pipeline cache; the journal stays
            forget("*.yrpc")
            once("cache_lost_no_journal", [])
            forget("*.yrpc")
            once("cache_lost_journal", ["--compute-prewarm"])
        once("cache_warm_journal", ["--compute-prewarm"])
        result["journal_kib"] = round(sum(f.stat().st_size for f in cache.glob("*.yrcj")) / 1024, 1)
    finally:
        for k, v in old.items():
            os.environ.pop(k, None) if v is None else os.environ.__setitem__(k, v)
        shutil.rmtree(cache, ignore_errors=True)
    return result


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--shots")
    ap.add_argument("--mode", default="leak,hitch,prewarm")
    ap.add_argument("--trips", type=int, default=12)
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    logs = Path(tempfile.mkdtemp(prefix="g1c_logs_"))
    for mode in a.mode.split(","):
        r = {"leak": lambda: leak(logs, a.trips), "hitch": lambda: hitch(logs, a.trips),
             "heavy": lambda: heavy(logs, a.trips),
             "leak_heavy": lambda: leak(logs, a.trips, settle=10, **HEAVY), "prewarm": lambda: prewarm(logs),
             "forest": lambda: hitch(logs, a.trips, **FOREST),
             "leak_forest": lambda: leak(logs, a.trips, settle=10, **FOREST),
             "shots": lambda: shots(logs, Path(a.shots))}[mode]()
        r["gpu_background_pct"] = perf_gate.gpu_background()
        (out / f"{mode}.json").write_text(json.dumps(r, indent=1, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
        print(mode, json.dumps(r)[:6000])
    print("logs", logs)


if __name__ == "__main__":
    main()
