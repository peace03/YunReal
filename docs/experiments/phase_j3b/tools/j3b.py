"""Phase J-3b captures and timings over the engine MCP (headless, no window).
   python -P j3b.py faces --exe player.exe --out dir [--skins a,b] [--poses rest,smile] [--cams CamFace,CamEye] [--validation]
   python -P j3b.py perf  --exe player.exe [--runs "label|hair|skin;..."] [--cams CamFace,CamFront] [--pose smile]   per-pass GPU ms
Other options (--set, --char, --scene-set) are those of ../../phase_j3/tools/j3.py."""
import argparse
import json
import os
import sys
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "phase_j3", "tools"))
import j3  # noqa: E402


def both(**w):
    return {k + s: v for k, v in w.items() for s in ("Left", "Right")}


POSES = {
    "rest": {},
    "smile": both(mouthSmile=1.0, cheekSquint=0.8, eyeSquint=0.6),
    "raise": {"browInnerUp": 1.0, **both(browOuterUp=1.0, eyeWide=0.6)},
    "frown": both(browDown=1.0, eyeSquint=0.4, noseSneer=0.5),
    "half": both(eyeBlink=0.5),
    "blink": both(eyeBlink=1.0),
    "wink": {"eyeBlinkLeft": 1.0, "cheekSquintLeft": 0.8, "mouthSmileLeft": 0.8},
}


def shoot(m, a, label):
    for pose in a.poses.split(","):
        if pose != "rest":
            m.call("facial.set", weights=POSES[pose], fade_in_s=0.0)
        for cam in a.cams.split(","):
            m.shot(os.path.join(a.out, f"{a.tag}{label}_{pose}_{cam[3:].lower()}.png"), cam, a.frames)


def faces(a):
    def one(skin):
        j3.run(a, skin, None, lambda m: shoot(m, a, j3.name_of(skin)))
    with ThreadPoolExecutor(2) as pool:
        list(pool.map(one, a.skins.split(",")))


def perf(a):
    """One player at a time; of three profiles the one with the lowest median frame counts."""
    rows = []
    for cam in a.cams.split(","):
        for run in a.runs.split(";"):
            label, hair, skin = run.split("|")
            a.char = ["hair=" + json.dumps(hair)]

            def body(m):
                if a.pose != "rest":
                    m.call("facial.set", weights=POSES[a.pose], fade_in_s=0.0)
                r = min((m.call("render.profile_frame", frames=a.frames, warmup_frames=40) for _ in range(3)), key=lambda x: x["total_gpu_ms"])
                sums = {}
                for p in r["passes"]:
                    if "hair_" in p["pass_name"] or "skin_" in p["pass_name"]:
                        sums[p["pass_name"]] = round(sums.get(p["pass_name"], 0.0) + p["gpu_time_ms"], 3)
                rows.append({"camera": cam, "label": label, "gpu_ms": r["total_gpu_ms"], "p50_ms": r["p50_ms"], "p99_ms": r["p99_ms"],
                             "heap_allocs_p50": r["heap_allocs_p50"], "passes": sums})
                print(f"{cam} {label}: GPU {r['total_gpu_ms']:.2f} p50 {r['p50_ms']:.2f} p99 {r['p99_ms']:.2f} ms", json.dumps(sums), flush=True)
            j3.run(a, skin, cam, body)
    if a.out:
        with open(os.path.join(a.out, a.tag + "perf.json"), "w", encoding="utf-8") as f:
            json.dump(rows, f, indent=1)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["faces", "perf"])
    ap.add_argument("--exe", required=True)
    ap.add_argument("--scene", default=j3.SCENE)
    ap.add_argument("--skins", default="skin/j3b_expressive.skin.json")
    ap.add_argument("--poses", default="rest,smile,raise,frown,half,blink")
    ap.add_argument("--pose", default="rest")
    ap.add_argument("--runs", default="J-3|hair/j1_long_wavy.hair.json|skin/j3_natural.skin.json;J-3b|hair/j3b_long_wavy_fast.hair.json|skin/j3b_expressive.skin.json")
    ap.add_argument("--cams", default="CamFace,CamEye")
    ap.add_argument("--tag", default="")
    ap.add_argument("--set", action="append", default=[])
    ap.add_argument("--char", action="append", default=[])
    ap.add_argument("--scene-set", action="append", default=[])
    ap.add_argument("--frames", type=int, default=24)
    ap.add_argument("--width", type=int, default=0)
    ap.add_argument("--height", type=int, default=1080)
    ap.add_argument("--validation", action="store_true")
    ap.add_argument("--out", default="")
    args = ap.parse_args()
    args.scene = os.path.abspath(args.scene)
    args.width = args.width or (1920 if args.what == "perf" else 1080)
    if args.out:
        os.makedirs(args.out, exist_ok=True)
    {"faces": faces, "perf": perf}[args.what](args)
