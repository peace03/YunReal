"""Style preset captures, photoreal = 0 px proof and GPU timings over the engine MCP (release player, headless).
   python -P style.py shots|zero|bench|seq --exe player.exe [--base old_player.exe --base-root old_tree] [--out dir]
shots: every preset on every scene, perspective and isometric   zero: old build + old shaders vs new build
bench: 1080p GPU ms per preset, on / off interleaved            seq: frames of a moving view (stability)"""
import argparse
import json
import os
import statistics
import subprocess
import tempfile

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
PRESETS = ["photoreal", "cel_shading", "retro_3d", "pixel_art", "sketch", "watercolor", "1bit", "wireframe"]
SCENES = {  # name: (path, camera, isometric settings or None)
    "fx": ("samples/fx/fx_showcase.yun.scene.json", "CamObjects", {"ortho_height_m": 6, "focus": [0, 0.8, 0]}),
    "arena": ("samples/03_vertical_slice/scenes/arena.yun.scene.json", "", {"ortho_height_m": 14, "focus": [0, 0.5, 0]}),
    "grass": ("samples/grass/biome_demo.yun.scene.json", "", {"ortho_height_m": 24, "focus": [0, 1, 0]}),
    "skyline": ("samples/skyline42/skyline42_pose.yun.scene.json", "", None),
    "spheres": ("samples/01_pbr_gallery/pbr_spheres.yun.scene.json", "", None),
    "pathd": ("docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json", "", {"ortho_height_m": 26}),
}


class Mcp:
    def __init__(self, exe, scene, w=1920, h=1080, validation=False, root=REPO):
        cmd = [exe, "--mcp", "--scene", os.path.join(root, scene), "--width", str(w), "--height", str(h)]
        if not validation:
            cmd.append("--no-validation")
        self.w, self.h, self.n = w, h, 0
        self.log = tempfile.TemporaryFile("w+", encoding="utf-8", errors="replace")
        self.p = subprocess.Popen(cmd, cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                  text=True, encoding="utf-8", bufsize=1, creationflags=0x08000000)  # no window
        self.rpc("initialize", {})

    def rpc(self, method, params):
        self.n += 1
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.n, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            self.log.seek(0)
            raise RuntimeError("player exited: " + self.log.read()[-2000:])
        return json.loads(line)

    def call(self, tool, **args):
        r = self.rpc("tools/call", {"name": tool, "arguments": args})
        if "error" in r or r["result"].get("isError"):
            raise RuntimeError(f"{tool}: {json.dumps(r, ensure_ascii=False)[:600]}")
        return json.loads(r["result"]["content"][0]["text"])

    def shot(self, out, camera="", frames=24):
        with tempfile.TemporaryDirectory(prefix="style_aov_") as d:
            self.call("render.capture_aov", camera_entity=camera, width=self.w, height=self.h, aovs=["lit"],
                      output_dir=d, frames=frames)
            src = [os.path.join(d, f) for f in os.listdir(d) if "lit" in f and f.endswith(".png")]
            with open(src[0], "rb") as f, open(out, "wb") as g:
                g.write(f.read())

    def close(self):
        self.p.stdin.close()
        self.p.wait(60)
        self.log.seek(0)
        lines = [x for x in self.log.read().splitlines() if "validation" in x.lower() or "VUID" in x or "[error]" in x.lower()]
        print("validation / error lines in the log:", len(lines), *lines[:4], flush=True)
        return len(lines)


def pick(a, names):
    return [n for n in names if not a.only or n in a.only.split(",")]


def shots(a):
    out = {}
    for name in pick(a, SCENES):
        path, cam, iso = SCENES[name]
        m = Mcp(a.exe, path, validation=not a.no_validation)
        for view in ("persp", "iso") if iso else ("persp",):
            if a.views and view not in a.views.split(","):
                continue
            if view == "iso":
                m.call("camera.set_projection", mode="isometric", **({"camera_entity": cam} if cam else {}), **iso)
            for p in a.presets.split(",") if a.presets else PRESETS:
                m.call("render.set_style_preset", preset=p)
                m.shot(os.path.join(a.out, f"{name}_{view}_{p}.png"), cam)
        out[name] = m.close()
        print(name, "done", flush=True)
    return out


def zero(a):
    from PIL import Image, ImageChops
    res = {}
    for name in pick(a, SCENES):
        path, cam, _ = SCENES[name]
        files = {}
        for tag, exe, root in [(f"old{i}", a.base, a.base_root) for i in range(a.repeats)] + \
                              [(f"new{i}", a.exe, REPO) for i in range(a.repeats)]:
            m = Mcp(exe, path, root=root)
            files[tag] = os.path.join(a.out, f"zero_{name}_{tag}.png")
            m.shot(files[tag], cam)
            m.close()
        img = {k: Image.open(v).convert("RGB") for k, v in files.items()}

        def diff(x, y):
            r, g, b = ImageChops.difference(img[x], img[y]).split()  # any channel, by any amount
            d = ImageChops.lighter(ImageChops.lighter(r, g), b)
            return img[x].width * img[x].height - d.histogram()[0]
        old, new = [k for k in img if k[0] == "o"], [k for k in img if k[0] == "n"]
        # Closest and farthest pair of runs: a scene that is not bit-exact between runs of one build shows here.
        span = lambda pairs: [min(v), max(v)] if (v := [diff(x, y) for x, y in pairs]) else []
        res[name] = {"old_vs_new_px": span([(x, y) for x in old for y in new]),
                     "old_vs_old_px": span([(x, y) for x in old for y in old if x < y]),
                     "new_vs_new_px": span([(x, y) for x in new for y in new if x < y])}
        print(name, res[name], flush=True)
    return res


def bench(a):
    """Medians of the passes over single profiled frames; every preset right after its own photoreal run."""
    res = {}
    for name in pick(a, ["fx", "grass", "pathd"]):
        path, _, _ = SCENES[name]
        m = Mcp(a.exe, path)
        samples = {}

        def sample(key):
            m.call("render.profile_frame", frames=1, warmup_frames=15)
            for _ in range(a.samples):
                r = m.call("render.profile_frame", frames=1, warmup_frames=1)
                row = samples.setdefault(key, {})
                for p in r["passes"]:
                    row.setdefault(p["pass_name"], []).append(p["gpu_time_ms"])
                row.setdefault("TOTAL", []).append(r["total_gpu_ms"])
        m.call("render.profile_frame", frames=200, warmup_frames=300)
        for _ in range(a.rounds):
            for p in PRESETS[1:]:
                m.call("render.set_style_preset", preset="photoreal")
                sample((p, "off"))
                m.call("render.set_style_preset", preset=p)
                sample((p, "on"))
        med = lambda v: statistics.median(v) if v else 0.0
        out = {}
        for p in PRESETS[1:]:
            on, off = samples[(p, "on")], samples[(p, "off")]
            new = {k: round(med(v), 3) for k, v in on.items() if k not in off}
            out[p] = {"photoreal_ms": round(med(off["TOTAL"]), 3), "preset_ms": round(med(on["TOTAL"]), 3),
                      "style_passes_ms": round(sum(new.values()), 3), "passes": new}
            print(name, p, json.dumps(out[p]), flush=True)
        res[name] = out
        m.close()
    return res


def seq(a):
    """Share of changed pixels between frames of a slowly turning isometric view, per preset."""
    from PIL import Image, ImageChops
    path, cam, iso = SCENES["fx"]
    m = Mcp(a.exe, path)
    res = {}
    for p in PRESETS:
        m.call("render.set_style_preset", preset=p)
        last, shares = None, []
        for i in range(6):
            m.call("camera.set_projection", camera_entity=cam, mode="isometric", **{**iso, "focus": [0.004 * i, 0.8, 0]})
            f = os.path.join(a.out, "seq_tmp.png")
            m.shot(f, cam, frames=8)
            img = Image.open(f).convert("L")
            if last:
                d = ImageChops.difference(img, last).point(lambda v: 255 if v > 24 else 0)
                shares.append(d.histogram()[255] / (img.width * img.height))
            last = img
        res[p] = round(100 * statistics.mean(shares), 2)
        print(p, res[p], "% of pixels change by more than 24/255 per 4 mm step", flush=True)
    os.remove(f)
    m.close()
    return res


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["shots", "zero", "bench", "seq"])
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe"))
    ap.add_argument("--base")
    ap.add_argument("--base-root", default=REPO)
    ap.add_argument("--out", default=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "style_shots"))
    ap.add_argument("--json")
    ap.add_argument("--only", default="", help="scene names")
    ap.add_argument("--presets", default="")
    ap.add_argument("--views", default="")
    ap.add_argument("--no-validation", action="store_true")
    ap.add_argument("--repeats", type=int, default=2, help="zero: runs per build")
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--samples", type=int, default=12)
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    result = globals()[args.mode](args)
    if args.json and result:
        with open(args.json, "w", encoding="utf-8", newline="\n") as f:
            json.dump(result, f, indent=1)
            f.write("\n")
