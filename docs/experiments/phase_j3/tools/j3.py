"""Phase J-3 captures and timings over the engine MCP (headless, no window).
   python -P j3.py shots --exe player.exe --out dir [--skins ",skin/j3_natural.skin.json"] [--cams CamFace,...] [--validation]
   python -P j3.py perf  --exe player.exe --out dir      "" = plain material, then the recipe
   python -P j3.py zero  --exe new_player.exe --base old_player.exe    off = same pixels, same passes, on five scenes
--set eyes.pupil=0.5 changes recipe values for a run; --char k=v changes SkinnedCharacter fields (hair=, garments=...)."""
import argparse
import json
import os
import sys
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "phase_j1", "tools"))
import j1  # noqa: E402  (Mcp client and the zero-difference check)

SCENE = os.path.join(j1.REPO, "samples", "skyline42", "skyline42_j3_skin.yun.scene.json")
_serial = iter(range(1000))


def value(v):
    try:
        return json.loads(v)
    except ValueError:
        return v


def scene_with(a, skin, primary=None):
    with open(a.scene, encoding="utf-8") as f:
        doc = json.load(f)
    tag, temp, base = f"_tmp{os.getpid()}_{next(_serial)}", [], os.path.dirname(a.scene)
    if a.set and skin:
        with open(os.path.join(base, skin), encoding="utf-8") as f:
            r = json.load(f)
        for s in a.set:
            path, v = s.split("=")
            node, keys = r, path.split(".")
            for k in keys[:-1]:
                node = node.setdefault(k, {})
            node[keys[-1]] = value(v)
        skin = skin.replace(".skin.json", f"{tag}.skin.json")
        temp.append(os.path.join(base, skin))
        with open(temp[-1], "w", encoding="utf-8") as f:
            json.dump(r, f)
    for e in doc["entities"]:
        c = e["components"]
        if "SkinnedCharacter" in c:
            c["SkinnedCharacter"].pop("skin", None)
            if skin:
                c["SkinnedCharacter"]["skin"] = skin
            for s in a.char:
                k, v = s.split("=", 1)
                c["SkinnedCharacter"][k] = value(v)
        for s in a.scene_set:  # entity.Component.field=value
            path, v = s.split("=", 1)
            i, comp, field = path.split(".")
            if e["id"] == i:
                c[comp][field] = value(v)
        if primary and "Camera" in c:
            c["Camera"]["primary"] = e["id"] == primary
    out = a.scene.replace(".yun.scene.json", f"{tag}.yun.scene.json")
    with open(out, "w", encoding="utf-8") as f:
        json.dump(doc, f)
    return out, temp + [out]


def name_of(skin):
    return os.path.basename(skin).replace(".skin.json", "") if skin else "plain"


def run(a, skin, primary, body):
    scene, temp = scene_with(a, skin, primary)
    try:
        m = j1.Mcp(a.exe, scene, a.width, a.height, a.validation)
        m.call("render.profile_frame", frames=2, warmup_frames=0)
        st = m.call("character.status")
        print(name_of(skin), "skipped", st["skipped"], st["skip_error"], "skin draws", st.get("skin_draws"),
              "bind KB %.0f" % (st.get("skin_gpu_bytes", 0) / 1024), "load_ms %.0f" % st["load_ms"], flush=True)
        body(m)
        if a.validation:
            r = m.call("render.profile_frame", frames=1, warmup_frames=0)
            print({k: v for k, v in r.items() if k.startswith("validation")})
        m.close()
    finally:
        for f in temp:
            os.remove(f)


def shots(a):
    def one(skin):
        def body(m):
            for cam in a.cams.split(","):
                m.shot(os.path.join(a.out, f"{a.tag}{name_of(skin)}_{cam[3:].lower()}.png"), cam, a.frames)
        run(a, skin, None, body)
    with ThreadPoolExecutor(2) as pool:
        list(pool.map(one, a.skins.split(",")))


def perf(a):
    """One player at a time: timings of parallel players would disturb each other."""
    out = {}
    for cam in a.cams.split(","):
        for skin in a.skins.split(","):
            def body(m):
                r = m.call("render.profile_frame", frames=a.frames, warmup_frames=40)
                key = f"{cam[3:]} {name_of(skin)}"
                out[key] = r
                hp = {p["pass_name"]: round(p["gpu_time_ms"], 3) for p in r["passes"] if "skin_" in p["pass_name"]}
                print(key, "frame p50 %.2f p99 %.2f ms, GPU %.2f CPU %.2f ms, VRAM %.1f MB, heap allocs p50 %d" % (
                    r["p50_ms"], r["p99_ms"], r["total_gpu_ms"], r["total_cpu_ms"], r["vram_usage_mb"], r["heap_allocs_p50"]), json.dumps(hp), flush=True)
            run(a, skin, cam, body)
    if a.out:
        with open(os.path.join(a.out, "perf.json"), "w", encoding="utf-8") as f:
            json.dump(out, f, indent=1)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["shots", "perf", "zero"])
    ap.add_argument("--exe", required=True)
    ap.add_argument("--base", default="")
    ap.add_argument("--scene", default=SCENE)
    ap.add_argument("--skins", default="skin/j3_natural.skin.json")
    ap.add_argument("--tag", default="")
    ap.add_argument("--cams", default="CamFace,CamEye,CamClose,CamSide")
    ap.add_argument("--set", action="append", default=[])
    ap.add_argument("--char", action="append", default=[])
    ap.add_argument("--scene-set", action="append", default=[])
    ap.add_argument("--frames", type=int, default=24)
    ap.add_argument("--width", type=int, default=1080)
    ap.add_argument("--height", type=int, default=1080)
    ap.add_argument("--validation", action="store_true")
    ap.add_argument("--out", default="")
    args = ap.parse_args()
    args.scene = os.path.abspath(args.scene)
    if args.out:
        os.makedirs(args.out, exist_ok=True)
    if args.what == "zero":
        j1.zero(argparse.Namespace(**{**vars(args), "hair": "", "pose": "", "pose_time": 0.0}))
    else:
        {"shots": shots, "perf": perf}[args.what](args)
