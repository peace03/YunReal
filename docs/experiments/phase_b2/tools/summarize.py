# Item 180: turns the raw runs under docs/experiments/phase_b2/out/ (git-ignored) into the committed
# results/*.json. python -P docs/experiments/phase_b2/tools/summarize.py
import csv
import glob
import json
import os
import statistics

HERE = os.path.dirname(os.path.abspath(__file__))
B2 = os.path.abspath(os.path.join(HERE, ".."))
OUT = os.path.join(B2, "out")
RES = os.path.join(B2, "results")


def load(p):
    with open(p, encoding="utf-8") as f:
        return json.load(f)


def dump(name, obj):
    os.makedirs(RES, exist_ok=True)
    with open(os.path.join(RES, name), "w", encoding="utf-8") as f:
        json.dump(obj, f, indent=1, ensure_ascii=False)
    print("wrote", name)


def pso_ab():
    rows = {}
    for p in sorted(glob.glob(os.path.join(OUT, "pso_ab", "d12_*_r*.json"))):
        cond = os.path.basename(p)[4:].rsplit("_r", 1)[0]
        fu = load(p)["first_use"]
        rows.setdefault(cond, []).append({
            "pipelines_first_frame": fu["pipelines_created"],
            "pipeline_ms_first_frame": round(fu["pipeline_create_ms"], 2),
            "pipelines_total": fu["pipelines_created_total"],
            "pipeline_ms_total": round(fu["pipeline_create_total_ms"], 2),
            "pipeline_max_single_ms": round(fu["pipeline_create_max_ms"], 2),
            "cache_loaded_bytes": fu["pipeline_cache_loaded_bytes"]})
    med = {c: {k: statistics.median(r[k] for r in rs) for k in rs[0]} for c, rs in rows.items()}
    dump("pso_cache_ab.json", {
        "scene": "path D forest_cabin_d12, 1920x1080, release, validation off",
        "conditions": {
            "cold_off": "app pipeline cache off, exe copied to a new folder",
            "drv_off": "app pipeline cache off, normal exe path",
            "cold_app": "app pipeline cache on (seeded), exe copied to a new folder",
            "warm": "app pipeline cache on (seeded), normal exe path"},
        "first_ever_cold_run_note": "first run on this machine (driver shader cache empty too): 86 pipelines 2030 ms total, "
                                    "36 in the first frame 1774.7 ms (probe1, before these rounds)",
        "median_of_3": med, "runs": rows})


def frame_log(path):
    with open(path, encoding="utf-8") as f:
        rows = list(csv.DictReader(f))
    ms = [float(r["frame_ms"]) for r in rows]
    tail = sorted(ms[400:])
    hot = [float(r["hot_reload_ms"]) for r in rows[1:]]
    return {"frames": len(rows), "first_frames_ms": [round(x, 1) for x in ms[:5]],
            "first_frame_pipelines": int(rows[0]["pipelines"]),
            "frames_400plus_p50_ms": tail[len(tail) // 2], "frames_400plus_p99_ms": tail[int(len(tail) * 0.99)],
            "max_ms_all": max(ms), "hot_reload_ms_mean": round(sum(hot) / len(hot), 3),
            "heap_allocs_p50": sorted(int(r["heap_allocs"]) for r in rows)[len(rows) // 2]}


def stutter():
    win = {}
    for tag in ("prewarm", "noprewarm"):
        for prefix, label in (("d12_", "before_hot_reload_throttle"), ("final_d12_", "final")):
            p = os.path.join(OUT, "win", f"{prefix}{tag}.csv")
            if os.path.isfile(p):
                win[f"{label}_{tag}"] = frame_log(p)
    res = {}
    for name in ("residual_d12", "residual2_d12"):
        p = os.path.join(OUT, f"{name}.trace.json")
        if not os.path.isfile(p):
            continue
        ev = [e for e in load(p)["traceEvents"] if e.get("ph") == "X"]
        rf = next(e for e in ev if e["name"] == "render_frame")
        agg = {}
        for e in ev:
            if e["ts"] >= rf["ts"] and e["ts"] + e["dur"] <= rf["ts"] + rf["dur"]:
                agg[e["name"]] = agg.get(e["name"], 0.0) + e["dur"] / 1000.0
        res[name] = {k: round(v, 1) for k, v in sorted(agg.items(), key=lambda x: -x[1])[:16]}
    dump("first_frame_stutter.json", {
        "scene": "path D forest_cabin_d12, 1920x1080, release",
        "windowed_player_frame_log": win,
        "windowed_note": "windowed frames are vsync paced (~60 Hz); first_frames_ms[0] is the first gameplay frame",
        "mcp_first_frame_after_preload_only_ms": res,
        "residual_note": "scene.prewarm frames 0 (models preloaded), then the first rendered frame traced: what the "
                         "loading screen prewarm hides. residual2 = after the parallel foliage mesh preparation"})


def heap():
    out = {}
    for name in ("probe3_d12", "heap_after_d12", "heap_after2_d12"):
        p = os.path.join(OUT, f"{name}.trace.json")
        if not os.path.isfile(p):
            continue
        ev = [e for e in load(p)["traceEvents"] if e.get("ph") == "X"]
        frames = [e for e in ev if e["name"] == "render_frame"]
        steady = frames[2:] if name == "probe3_d12" else frames
        zones = {}
        for e in ev:
            if any(f["ts"] <= e["ts"] and e["ts"] + e["dur"] <= f["ts"] + f["dur"] for f in steady):
                zones[e["name"]] = zones.get(e["name"], 0) + e["args"].get("heap_allocs", 0)
        out[name] = {k: round(v / len(steady)) for k, v in sorted(zones.items(), key=lambda x: -x[1])[:10]}
    dump("heap_allocs.json", {
        "scene": "path D forest_cabin_d12, steady frames, allocations per frame by profile zone (inclusive)",
        "probe3_d12": "before (origin/main record path)",
        "heap_after_d12": "build_binding_sets scratch + flat volatile ops + graphics states by index",
        "heap_after2_d12": "+ reused nvrhi::BindingSetDesc per set index, dispatch / indirect states by index",
        "zones": out})


def p50():
    p = os.path.join(OUT, "p50_quiet.json")
    if os.path.isfile(p):
        dump("p50_quiet.json", load(p))


if __name__ == "__main__":
    pso_ab()
    stutter()
    heap()
    p50()
