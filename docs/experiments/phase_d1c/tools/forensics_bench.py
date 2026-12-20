# Item 205 (Phase D1-c): forensic cost benches and comparisons at 1080p on the Skyline 42 unit 4207
# scenes (samples/skyline42/skyline42_d1c*.yun.scene.json). Each bench runs in a fresh player session
# (yunreal_player --mcp), see ../../phase_d1a/tools/mcp_session.py.
#   frame    base / off / show: frame p50 / p99 and GPU ms of every forensic pass
#   scan     ID mask vs stencil-like jittered mask: GPU ms, frame-to-frame changed pixels (static camera)
#   holo     depth pre-pass vs plain additive: GPU ms, over-bright pixels where surfaces stack
#   timeline record 4 s (android + chair + 64 shards), scrub CPU us, back-and-forth pose hashes,
#            cache bytes vs all-VAT bytes
#   break    prefracture vs runtime fracture: break CPU ms, in-frame hitch (frame max vs p50),
#            physics step + debris CPU ms over the 2 s after the break vs no break
#   python -P docs/experiments/phase_d1c/tools/forensics_bench.py [--only frame,scan,...] [--exe ...]
import argparse
import json
import os
import statistics
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_d1a", "tools"))
from mcp_session import NEW_EXE, REPO, Session  # noqa: E402

D1C = os.path.join(REPO, "docs", "experiments", "phase_d1c")
OUT_REL = "docs/experiments/phase_d1c/out"
SCENES = {k: f"samples/skyline42/skyline42_d1c{s}.yun.scene.json" for k, s in (("base", "_base"), ("off", "_off"),
                                                                              ("show", ""))}


def session(kind, exe, tag):
    return Session(SCENES[kind], exe=exe, log=os.path.join(D1C, "out", f"bench_{tag}.log"))


def entity_index(kind, eid):
    with open(os.path.join(REPO, SCENES[kind]), encoding="utf-8") as f:
        doc = json.load(f)
    return next(i for i, e in enumerate(doc["entities"]) if e["id"] == eid)


def patch(s, kind, eid, comp, field, value):
    i = entity_index(kind, eid)
    s.call("scene.patch", patch=[{"op": "replace", "path": f"/entities/{i}/components/{comp}/{field}", "value": value}])


def passes(prof):
    out = {}
    for p in prof.get("passes", []):
        n = p.get("pass_name", "")
        out[n] = round(out.get(n, 0.0) + p.get("gpu_time_ms", 0.0), 4)
    return out


def profile(s, frames=300, warmup=120, **kw):
    prof = s.call("render.profile_frame", frames=frames, warmup_frames=warmup, **kw)
    ps = passes(prof)
    return {"p50_ms": prof["p50_ms"], "p99_ms": prof["p99_ms"], "max_ms": prof.get("max_ms"),
            "gpu_ms": prof["total_gpu_ms"], "validation_errors": prof["validation_errors"],
            "forensic_gpu_ms": {k: v for k, v in ps.items() if k.startswith("forensic")},
            "forensic_total_gpu_ms": round(sum(v for k, v in ps.items() if k.startswith("forensic")), 4)}, prof


def capture(s, name, frames=1, cam=None):
    out = f"{OUT_REL}/cap/{name}"
    args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": frames, "output_dir": out}
    if cam:
        args["camera_entity"] = cam
    s.call("render.capture_aov", **args)
    src = os.path.join(REPO, out)
    png = next(os.path.join(src, f) for f in sorted(os.listdir(src)) if f.endswith(".png"))
    return np.asarray(Image.open(png).convert("RGB")).astype(np.int16), png


def changed(a, b, thr=24):
    return int((np.abs(a - b).max(axis=2) > thr).sum())


def warm(s, steps=120):
    s.call("render.profile_frame", frames=1, warmup_frames=0)  # creates characters / forensic state
    s.call("sim.step", steps=steps)  # scan wave passes every target, the android idles, the chair settles


def bench_frame(exe):
    rows = []
    for kind in ("base", "off", "show"):
        s = session(kind, exe, f"frame_{kind}")
        try:
            warm(s)
            r, _ = profile(s)
            st = s.call("forensics.status")
            r.update(scene=kind, forensics_active=st.get("active"), scan_targets=st.get("scan_targets"),
                     glyphs=st.get("glyphs"), atlas_ms=st.get("atlas_ms"), init_ms=st.get("init_ms"))
        finally:
            s.close()
        rows.append(r)
        print(json.dumps(r), flush=True)
    return rows


def bench_scan(exe):
    rows = []
    s = session("show", exe, "scan")
    try:
        warm(s)
        for mode in ("off", "id", "jittered"):
            if mode == "off":
                s.call("forensics.scan", active=False)
            else:
                s.call("forensics.scan", active=True, mask=mode, wave_speed_mps=0.0)
            r, _ = profile(s, frames=240, warmup=60)
            # Static camera, converged TAA: consecutive frames differ only where something flickers.
            flick = []
            prev, _ = capture(s, f"scan_{mode}_f0", frames=8)
            for k in range(1, 5):
                cur, png = capture(s, f"scan_{mode}_f{k}", frames=1)
                flick.append(changed(prev, cur))
                prev = cur
            scan_gpu = sum(v for k, v in r["forensic_gpu_ms"].items() if k.startswith("forensic_scan"))
            row = {"mode": mode, "scan_gpu_ms": round(scan_gpu, 4), "p50_ms": r["p50_ms"],
                   "validation_errors": r["validation_errors"], "changed_px_per_frame": flick,
                   "changed_px_mean": statistics.mean(flick), "last_png": png}
            rows.append(row)
            print(json.dumps(row), flush=True)
    finally:
        s.close()
    return rows


def bench_holo(exe):
    rows = []
    s = session("show", exe, "holo")
    try:
        warm(s)
        s.call("forensics.scan", active=False)
        imgs = {}
        for mode in ("prepass", "additive", "none"):
            if mode == "none":
                patch(s, "show", "Reconstruction", "ForensicHologram", "enabled", False)
            else:
                patch(s, "show", "Reconstruction", "ForensicHologram", "prepass", mode == "prepass")
            r, _ = profile(s, frames=240, warmup=60)
            imgs[mode], png = capture(s, f"holo_{mode}", frames=8, cam="ViewPane")
            holo = sum(v for k, v in r["forensic_gpu_ms"].items() if k.startswith("forensic_holo"))
            rows.append({"mode": mode, "holo_gpu_ms": round(holo, 4), "p50_ms": r["p50_ms"],
                         "validation_errors": r["validation_errors"], "png": png})
        lum = lambda im: im @ np.array([0.2126, 0.7152, 0.0722])  # noqa: E731
        over = lum(imgs["additive"]) - lum(imgs["prepass"])
        rows.append({"overbright_px_additive_vs_prepass": int((over > 8).sum()),
                     "overbright_max": float(over.max()),
                     "holo_px_prepass": int((np.abs(lum(imgs["prepass"]) - lum(imgs["none"])) > 8).sum())})
        for r in rows:
            print(json.dumps(r), flush=True)
    finally:
        s.close()
    return rows


def bench_timeline(exe):
    s = session("show", exe, "timeline")
    try:
        warm(s, steps=1)
        s.call("forensics.scan", active=False)
        s.call("forensics.break", entity="GlassPane")
        rec = []
        for _ in range(240):  # 4 s at 60 Hz, a rendered frame per step (keys are taken per frame)
            s.call("sim.step", steps=1)
            s.call("render.profile_frame", frames=1, warmup_frames=0)
            rec.append(s.call("forensics.status")["timeline"]["record_us"])
        st = s.call("forensics.status")
        times = [0.5, 3.0, 1.2, 0.5, 3.0, 2.2, 0.5]
        tl = s.call("forensics.timeline", mode="scrub", time_s=1.2, hash_times=times)["timeline"]
        prof, _ = profile(s, frames=240, warmup=30)
        sc = s.call("forensics.status")["timeline"]
        sweeps = []
        for t in (3.6, 0.1, 2.0, 0.7):  # scrub to several times: CPU per frame
            s.call("forensics.timeline", time_s=t)
            s.call("render.profile_frame", frames=10, warmup_frames=0)
            sweeps.append(s.call("forensics.status")["timeline"]["scrub_us"])
        hashes = tl["hashes"]
        same = all(hashes[i] == hashes[j] for i in range(len(times)) for j in range(len(times)) if times[i] == times[j])
        ch = s.call("character.status")
        verts = ch.get("vertices_this_frame") or 0
        row = {"keyframes": st["timeline"]["keyframes"], "tracks": st["timeline"]["tracks"],
               "joints": st["timeline"]["joints"], "cache_bytes": st["timeline"]["bytes"],
               "cache_capacity": st["timeline"]["capacity"], "record_us_mean": round(statistics.mean(rec), 3),
               "record_us_max": round(max(rec), 3), "scrub_us": sc["scrub_us"], "scrub_us_max": sc["scrub_us_max"],
               "scrub_us_sweeps": sweeps, "scrub_frames": sc["scrub_frames"], "hash_times": times, "hashes": hashes,
               "hash_back_and_forth_identical": same, "scrub_p50_ms": prof["p50_ms"],
               "validation_errors": prof["validation_errors"], "android_skinned_vertices": verts,
               "shards": 64, "shard_vertices": None}
        ds = s.call("forensics.status")["destructibles"]
        shard_tris = ds[0]["triangles"] if ds else 0
        row["shard_vertices"] = shard_tris * 3
        # All-VAT: every recorded vertex (android + shard meshes) as 16 B per vertex per keyframe.
        kf = row["cache_capacity"]
        row["vat_bytes_full_cache"] = (verts + shard_tris * 3) * kf * 16
        row["pose_cache_bytes_full_cache"] = row["cache_bytes"]
        print(json.dumps(row), flush=True)
    finally:
        s.close()
    return [row]


def bench_break(exe):
    rows = []
    for mode in ("prefracture", "runtime"):
        for how in ("mcp", "frame"):
            s = session("show", exe, f"break_{mode}_{how}")
            try:
                if mode == "runtime":
                    patch(s, "show", "GlassPane", "Destructible", "fracture", "runtime")
                warm(s, steps=30)
                s.call("forensics.scan", active=False)
                st0 = s.call("forensics.status")["destructibles"][0]
                row = {"mode": mode, "how": how, "load_fracture_ms": st0["fracture_ms"],
                       "prefractured_at_load": st0["prefractured"]}
                if how == "mcp":
                    phys0 = []
                    for _ in range(120):  # 2 s without the break: physics step baseline
                        s.call("sim.step", steps=1)
                        phys0.append(s.call("physics.stats").get("step_ms", 0.0))
                    br = s.call("forensics.break", entity="GlassPane")
                    row["break_ms"] = br["last_break_ms"]
                    phys, debris = [], []
                    for _ in range(120):  # 2 s of falling shards
                        s.call("sim.step", steps=1)
                        phys.append(s.call("physics.stats").get("step_ms", 0.0))
                        s.call("render.profile_frame", frames=1, warmup_frames=0)
                        debris.append(s.call("forensics.status")["debris_ms"])
                    row.update(physics_step_ms_no_break=round(statistics.mean(phys0), 4),
                               physics_step_ms_after_break=round(statistics.mean(phys), 4),
                               physics_step_ms_after_break_p99=round(float(np.percentile(phys, 99)), 4),
                               debris_ms_mean=round(statistics.mean(debris), 4),
                               debris_ms_max=round(max(debris), 4))
                    row["destruction_avg_ms"] = round(row["physics_step_ms_after_break"] - row["physics_step_ms_no_break"]
                                                      + row["debris_ms_mean"], 4)
                    awake = s.call("physics.stats")
                    row["bodies_awake_after_2s"] = awake.get("active_bodies")
                else:
                    s.call("forensics.break", entity="GlassPane", defer=True)  # breaks inside the next frame
                    prof = s.call("render.profile_frame", frames=60, warmup_frames=0, include_samples=True)
                    samples = prof.get("frame_ms") or []
                    row.update(frame_p50_ms=prof["p50_ms"], frame_p99_ms=prof["p99_ms"], frame_max_ms=prof.get("max_ms"),
                               first_frame_ms=samples[0] if samples else None,
                               break_ms=s.call("forensics.status")["destructibles"][0]["break_ms"],
                               validation_errors=prof["validation_errors"])
            finally:
                s.close()
            rows.append(row)
            print(json.dumps(row), flush=True)
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=NEW_EXE)
    ap.add_argument("--only", default="frame,scan,holo,timeline,break")
    ap.add_argument("--out", default="docs/experiments/phase_d1c/results/forensics_bench.json")
    a = ap.parse_args()
    os.makedirs(os.path.join(D1C, "out", "cap"), exist_ok=True)
    os.makedirs(os.path.join(D1C, "results"), exist_ok=True)
    res = {}
    for name in a.only.split(","):
        res[name] = globals()[f"bench_{name}"](a.exe)
    path = os.path.join(REPO, a.out)
    old = {}
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            old = json.load(f)
    old.update(res)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(old, f, indent=1)


if __name__ == "__main__":
    main()
