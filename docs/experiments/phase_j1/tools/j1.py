"""Phase J-1 captures and timings over the engine MCP (headless, no window).
   python -P j1.py shots --exe player.exe --out dir --hair hair/j1_ringlets.hair.json[,...] [--cams CamFront,...] [--validation]
   python -P j1.py perf  --exe player.exe --hair ",hair/j1_long_wavy.hair.json" [--cams CamBody,CamFront] ("" = bald)
   python -P j1.py zero  --exe new_player.exe --base old_player.exe    off = same pixels, same passes, on five scenes
--set style.lift=0.4 changes recipe values for a run (a temporary recipe file next to the original)."""
import argparse
import json
import os
import subprocess
import tempfile

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
SCENE = os.path.join(REPO, "samples", "skyline42", "skyline42_j1_hair.yun.scene.json")


class Mcp:
    def __init__(self, exe, scene, w, h, validation):
        cmd = [os.path.abspath(exe), "--mcp", "--scene", scene, "--width", str(w), "--height", str(h)] + ([] if validation else ["--no-validation"])
        self.w, self.h, self.n = w, h, 0
        self.log = tempfile.TemporaryFile("w+", encoding="utf-8", errors="replace")
        self.p = subprocess.Popen(cmd, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                  text=True, encoding="utf-8", bufsize=1)
        self.rpc("initialize", {})

    def rpc(self, method, params):
        self.n += 1
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.n, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            self.log.seek(0)
            raise RuntimeError("player exited: " + self.log.read()[-3000:])
        return json.loads(line)

    def call(self, tool, **args):
        r = self.rpc("tools/call", {"name": tool, "arguments": args})
        if "error" in r or r["result"].get("isError"):
            raise RuntimeError(f"{tool}: {json.dumps(r, ensure_ascii=False)[:1200]}")
        return json.loads(r["result"]["content"][0]["text"])

    def shot(self, out, camera, frames=24, aov="lit"):
        with tempfile.TemporaryDirectory(prefix="j1_aov_") as d:
            self.call("render.capture_aov", camera_entity=camera, width=self.w, height=self.h, aovs=[aov], output_dir=d, frames=frames)
            src = [f for f in os.listdir(d) if aov in f and f.endswith(".png")]
            os.replace(os.path.join(d, src[0]), out)

    def close(self):
        self.p.stdin.close()
        self.p.wait(60)
        self.log.seek(0)
        lines = [x for x in self.log.read().splitlines() if "validation" in x.lower() or "VUID" in x or "[warn" in x or "[err" in x]
        print("validation / warning lines:", len(lines), *[x[:400] for x in lines[:8]], sep="\n  ")


def scene_with(a, hair, primary=None):
    """Scene copy next to the original with this recipe (and its --set changes) and primary camera."""
    with open(a.scene, encoding="utf-8") as f:
        doc = json.load(f)
    temp = []
    if a.set and hair:
        base = os.path.dirname(a.scene)
        with open(os.path.join(base, hair), encoding="utf-8") as f:
            r = json.load(f)
        for s in a.set:
            path, v = s.split("=")
            node, keys = r, path.split(".")
            for k in keys[:-1]:
                node = node.setdefault(k, {})
            try:
                node[keys[-1]] = json.loads(v)
            except ValueError:
                node[keys[-1]] = v
        hair = hair.replace(".hair.json", f"_tmp{os.getpid()}.hair.json")
        temp.append(os.path.join(base, hair))
        with open(temp[-1], "w", encoding="utf-8") as f:
            json.dump(r, f)
    for e in doc["entities"]:
        c = e["components"]
        if "SkinnedCharacter" in c:
            c["SkinnedCharacter"].pop("hair", None)
            if hair:
                c["SkinnedCharacter"]["hair"] = hair
            if a.pose:
                c["SkinnedCharacter"]["pose_clip"] = a.pose
                c["SkinnedCharacter"]["pose_time_s"] = a.pose_time
        if primary and "Camera" in c:
            c["Camera"]["primary"] = e["id"] == primary
    out = a.scene.replace(".yun.scene.json", f"_tmp{os.getpid()}.yun.scene.json")
    with open(out, "w", encoding="utf-8") as f:
        json.dump(doc, f)
    return out, temp + [out]


def name_of(hair):
    return os.path.basename(hair).replace(".hair.json", "") if hair else "bald"


def run(a, hair, primary, body):
    scene, temp = scene_with(a, hair, primary)
    try:
        m = Mcp(a.exe, scene, a.width, a.height, a.validation)
        m.call("render.profile_frame", frames=2, warmup_frames=0)
        st = m.call("character.status")
        c = st["list"][0]
        print(name_of(hair), "skipped", st["skipped"], st["skip_error"], json.dumps(c.get("hair")), "load_ms %.0f" % st["load_ms"])
        body(m)
        if a.validation:
            r = m.call("render.profile_frame", frames=1, warmup_frames=0)
            print({k: v for k, v in r.items() if k.startswith("validation")})
        m.close()
    finally:
        for f in temp:
            os.remove(f)


def shots(a):
    for hair in a.hair.split(","):
        def body(m):
            for cam in a.cams.split(","):
                m.shot(os.path.join(a.out, f"j1_{a.tag}{name_of(hair)}_{cam[3:].lower()}.png"), cam, a.frames)
        run(a, hair, None, body)


def perf(a):
    out = {}
    for cam in a.cams.split(","):
        for hair in a.hair.split(","):
            def body(m):
                r = m.call("render.profile_frame", frames=a.frames, warmup_frames=40)
                st = m.call("character.status")
                key = f"{cam[3:]} {name_of(hair)}"
                out[key] = r
                hp = {}
                for p in r["passes"]:
                    if "hair" in p["pass_name"] or "csm" in p["pass_name"]:
                        k = p["pass_name"] if "hair" in p["pass_name"] else "csm"
                        hp[k] = round(hp.get(k, 0.0) + p["gpu_time_ms"], 3)
                hp["hair total"] = round(sum(v for k, v in hp.items() if k != "csm"), 3)
                print(key, "frame p50 %.2f p99 %.2f ms, GPU %.2f CPU %.2f ms, VRAM %.0f MB, heap allocs p50 %d" % (
                    r["p50_ms"], r["p99_ms"], r["total_gpu_ms"], r["total_cpu_ms"], r["vram_usage_mb"], r["heap_allocs_p50"]))
                print("  passes", json.dumps(hp))
                print("  strands", st.get("hair_strands"), "of", st.get("hair_strands_total"), "points", st.get("hair_points"),
                      "tris", st.get("hair_triangles"), "groom MB %.1f" % (st.get("hair_gpu_bytes", 0) / 1048576))
            run(a, hair, cam, body)
    if a.out:
        with open(os.path.join(a.out, "perf.json"), "w", encoding="utf-8") as f:
            json.dump(out, f, indent=1)


ZERO_SCENES = ["samples/01_pbr_gallery", "samples/03_vertical_slice", "samples/skyline42/skyline42_d1d.yun.scene.json",
               "samples/skyline42/skyline42_i1b_garment.yun.scene.json", SCENE]


def pixels(path):
    from PIL import Image
    with Image.open(path) as im:
        return im.convert("RGBA").tobytes()


def zero(a):
    """Captures each scene with both players (and twice with the old one, for its own noise)."""
    worst = 0
    for name in ZERO_SCENES:
        scene = os.path.join(REPO, name)
        if os.path.isdir(scene):
            scene = sorted(os.path.join(d, f) for d, _, fs in os.walk(scene) for f in fs if f.endswith(".yun.scene.json"))[0]
        with open(scene, encoding="utf-8") as f:
            doc = json.load(f)
        cams = [e["id"] for e in doc["entities"] if "Camera" in e["components"]]
        cam = next((e["id"] for e in doc["entities"] if e["components"].get("Camera", {}).get("primary")), cams[0])
        temp = []
        if any(e["components"].get("SkinnedCharacter", {}).get("hair") for e in doc["entities"]):
            scene, temp = scene_with(argparse.Namespace(**{**vars(a), "scene": scene}), "", None)
        got = []
        try:
            for exe in (a.base, a.base, a.exe):
                m = Mcp(exe, scene, a.width, a.height, False)
                with tempfile.TemporaryDirectory(prefix="j1_zero_") as d:
                    m.shot(os.path.join(d, "x.png"), cam, a.frames)
                    px = pixels(os.path.join(d, "x.png"))
                r = m.call("render.profile_frame", frames=30, warmup_frames=10)
                got.append((px, [p["pass_name"] for p in r["passes"]], r["heap_allocs_p50"], r["vram_usage_mb"]))
                m.p.stdin.close()
                m.p.wait(60)
        finally:
            for f in temp:
                os.remove(f)
        diff = lambda u, v: sum(u[i:i + 4] != v[i:i + 4] for i in range(0, len(u), 4)) if u != v else 0
        noise, off = diff(got[0][0], got[1][0]), diff(got[1][0], got[2][0])
        worst = max(worst, off)
        print(f"{os.path.basename(scene)} [{cam}]: old/old {noise} px, old/new {off} px, passes equal {got[1][1] == got[2][1]} ({len(got[2][1])}), "
              f"heap allocs p50 {got[1][2]} -> {got[2][2]}, VRAM {got[1][3]:.0f} -> {got[2][3]:.0f} MB", flush=True)
    print("worst old/new", worst, "px")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["shots", "perf", "zero"])
    ap.add_argument("--exe", required=True)
    ap.add_argument("--base", default="")
    ap.add_argument("--scene", default=SCENE)
    ap.add_argument("--hair", default="hair/j1_long_wavy.hair.json")
    ap.add_argument("--tag", default="")
    ap.add_argument("--cams", default="CamFront,CamQuarter,CamSide,CamBack")
    ap.add_argument("--set", action="append", default=[])
    ap.add_argument("--pose", default="")
    ap.add_argument("--pose-time", type=float, default=0.0)
    ap.add_argument("--frames", type=int, default=24)
    ap.add_argument("--width", type=int, default=1080)
    ap.add_argument("--height", type=int, default=1080)
    ap.add_argument("--validation", action="store_true")
    ap.add_argument("--out", default="")
    args = ap.parse_args()
    if args.out:
        os.makedirs(args.out, exist_ok=True)
    {"shots": shots, "perf": perf, "zero": zero}[args.what](args)
