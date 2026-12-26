"""Split view checks over the engine MCP (release player, headless; run after scripts/vulkan_env.ps1).
  python -P split_view.py shots --exe player.exe --out dir [--aovs lit,clay,wireframe] [--only arena,pathd]
  python -P split_view.py diff dirA dirB          per-channel pixel difference of equally named PNGs
  python -P split_view.py bench --exe player.exe  1080p frame ms with the view off / clay / wireframe, interleaved"""
import argparse
import importlib.util
import json
import os
import statistics
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("style", os.path.join(HERE, "..", "..", "style_presets", "tools", "style.py"))
style = importlib.util.module_from_spec(spec)
spec.loader.exec_module(style)
SCENES = {n: style.SCENES[n][:2] for n in ("arena", "spheres", "fx", "pathd")}


def shot(a, name):
    path, cam = SCENES[name]
    m = style.Mcp(a.exe, path, validation=True)
    d = os.path.join(a.out, name)
    m.call("render.capture_aov", camera_entity=cam, width=1920, height=1080, aovs=a.aovs.split(","), output_dir=d, frames=24)
    errors = m.close()
    return name, errors


def shots(a):
    names = [n for n in SCENES if not a.only or n in a.only.split(",")]
    small = [n for n in names if n != "pathd"]  # path D alone: it needs most of the 8 GB
    with ThreadPoolExecutor(3) as pool:
        done = list(pool.map(lambda n: shot(a, n), small))
    done += [shot(a, n) for n in names if n == "pathd"]
    print(done)
    return any(e for _, e in done)


def diff(a):
    import numpy as np
    from PIL import Image
    bad = 0
    for root, _, files in os.walk(a.dirs[0]):
        for f in sorted(files):
            p = os.path.join(root, f)
            q = os.path.join(a.dirs[1], os.path.relpath(p, a.dirs[0]))
            if not f.endswith(".png") or not os.path.isfile(q):
                continue
            x, y = (np.asarray(Image.open(i).convert("RGBA")).astype(int) for i in (p, q))
            n = int((x != y).any(axis=2).sum())
            bad += n
            print(os.path.relpath(p, a.dirs[0]), "different pixels:", n, "max:", int(abs(x - y).max()))
    return bad > 0


def bench(a):
    out = {}
    for name in (a.only or "pathd").split(","):
        path, cam = SCENES[name]
        m = style.Mcp(a.exe, path)
        m.call("scene.prewarm", frames=2)
        views = ["off", "clay", "wireframe"]
        for v in views:  # pipelines and the GPU clock settle outside the samples
            m.call("render.set_debug_view", view=v)
            m.call("render.profile_frame", frames=200, camera_entity=cam)
        rows = {v: [] for v in views}
        for _ in range(a.runs):
            for v in views:
                m.call("render.set_debug_view", view=v)
                r = m.call("render.profile_frame", frames=200, camera_entity=cam)
                rows[v].append({k: r[k] for k in ("p50_ms", "p99_ms", "validation_errors")})
                rows[v][-1]["view_gpu_ms"] = round(sum(p["gpu_time_ms"] for p in r["passes"] if p["pass_name"] == "style_final"), 3)
        m.close()
        out[name] = {v: {k: round(statistics.median(x[k] for x in r), 3) for k in r[0]} | {"p50_runs": [x["p50_ms"] for x in r]}
                     for v, r in rows.items()}
        print(name, json.dumps(out[name]), flush=True)
    if a.out:
        with open(a.out, "w", encoding="utf-8") as f:
            json.dump(out, f, indent=1)
    return False


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["shots", "diff", "bench"])
    ap.add_argument("dirs", nargs="*")
    ap.add_argument("--exe", default=os.path.join(style.REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe"))
    ap.add_argument("--out", default="")
    ap.add_argument("--aovs", default="lit")
    ap.add_argument("--only", default="")
    ap.add_argument("--runs", type=int, default=3)
    args = ap.parse_args()
    sys.exit(int({"shots": shots, "diff": diff, "bench": bench}[args.cmd](args)))
