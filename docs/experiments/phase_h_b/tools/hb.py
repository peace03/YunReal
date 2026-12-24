"""Phase H-b captures and timings over the engine MCP (release player).
   python hb.py biomes|lens|bench|zero [--exe player.exe] [--cwd repo-root] [--out dir]
biomes: 4 presets, two cameras + comparison sheet      lens: off / rain / splash / dust
bench:  interleaved GPU pass timings (grass presets, lens on/off)   zero: default frame hash inputs"""
import argparse
import json
import os
import statistics
import subprocess

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
DEMO = os.path.join(REPO, "samples", "grass", "biome_demo.yun.scene.json")
D12 = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_d", "forest_cabin_d12.yun.scene.json")
BIOMES = ["meadow", "autumn_gold", "dry_steppe", "swamp_reed"]


class Mcp:
    def __init__(self, a, scene, w=1920, h=1080, validation=False):
        cmd = [a.exe, "--mcp", "--scene", scene, "--width", str(w), "--height", str(h)]
        if not validation:
            cmd.append("--no-validation")
        self.log = open(os.path.join(a.tmp, "stderr.log"), "w", encoding="utf-8")
        self.w, self.h, self.n = w, h, 0
        self.p = subprocess.Popen(cmd, cwd=a.cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                  text=True, encoding="utf-8", bufsize=1)
        self.rpc("initialize", {})

    def rpc(self, method, params):
        self.n += 1
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.n, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError("player exited, see stderr.log")
        return json.loads(line)

    def call(self, tool, **args):
        r = self.rpc("tools/call", {"name": tool, "arguments": args})
        if "error" in r or r["result"].get("isError"):
            raise RuntimeError(f"{tool}: {json.dumps(r)[:600]}")
        return json.loads(r["result"]["content"][0]["text"])

    def shot(self, out, camera="", frames=24):
        d = out + "_aov"
        r = self.call("render.capture_aov", camera_entity=camera, width=self.w, height=self.h, aovs=["lit"],
                      output_dir=d, frames=frames)
        src = [os.path.join(d, f) for f in os.listdir(d) if "lit" in f and f.endswith(".png")]
        assert src, r
        os.replace(src[0], out)
        for f in os.listdir(d):
            os.remove(os.path.join(d, f))
        os.rmdir(d)

    def step(self, n):
        while n > 0:
            self.call("sim.step", steps=min(n, 120), fixed_dt=1 / 60)
            n -= 120

    def close(self):
        self.p.stdin.close()
        self.p.wait(30)


def sheet(paths, labels, out, cols=2, w=960):
    from PIL import Image, ImageDraw, ImageFont
    ims = [Image.open(p).convert("RGB") for p in paths]
    h = w * ims[0].height // ims[0].width
    rows = -(-len(ims) // cols)
    s = Image.new("RGB", (cols * w, rows * h))
    dr = ImageDraw.Draw(s)
    font = ImageFont.load_default(24)
    for i, (im, t) in enumerate(zip(ims, labels)):
        x, y = i % cols * w, i // cols * h
        s.paste(im.resize((w, h), Image.LANCZOS), (x, y))
        dr.rectangle((x, y, x + 24 + dr.textlength(t, font), y + 40), fill=(0, 0, 0))
        dr.text((x + 12, y + 6), t, fill=(255, 255, 255), font=font)
    s.save(out)


def biomes(a):
    m = Mcp(a, DEMO)
    for cam, tag in (("cam", "sunlit"), ("cam_sun", "backlit")):
        paths = []
        for b in BIOMES:
            m.call("grass.set", preset=b, reset=False)
            m.step(30)
            paths.append(os.path.join(a.out, f"hb_biome_{b}_{tag}.png"))
            m.shot(paths[-1], cam)
            print(b, tag, {k: m.call("grass.get")[k] for k in ("near_blades", "far_blades", "dropped")})
        sheet(paths, BIOMES, os.path.join(a.out, f"hb_biomes_4_{tag}.png"))
    m.close()


def lens(a):
    scene = a.scene or D12
    m = Mcp(a, scene)
    cam = a.camera
    n = lambda s: os.path.join(a.out, f"hb_lens_{a.tag}_{s}.png")
    m.call("weather.set", state="rain", intensity=1.0, transition_s=0)
    m.step(30)
    m.shot(n("rain_off"), cam)
    m.call("camera.lens", enabled=True)
    m.step(300)
    print(m.call("camera.lens"))
    m.shot(n("rain_on"), cam)
    m.call("weather.set", state="clear", transition_s=0)
    m.call("camera.lens", clear=True)
    m.step(30)
    m.shot(n("clear_off"), cam)
    m.call("camera.splash", kind="water", intensity=1.0)
    m.step(12)
    m.shot(n("splash_t0"), cam)
    m.step(120)
    m.shot(n("splash_t2s"), cam)
    m.call("camera.lens", clear=True)
    m.call("camera.splash", kind="dust", intensity=1.0, uv=[0.35, 0.6])
    m.step(6)
    m.shot(n("dust"), cam)
    m.close()
    names = ["rain_off", "rain_on", "clear_off", "splash_t0", "splash_t2s", "dust"]
    sheet([n(s) for s in names], names, os.path.join(a.out, f"hb_lens_{a.tag}_before_after.png"))


def bench(a):
    """GPU pass times are per frame, so each variant is read from many frames (median), and variants
    are interleaved over `rounds` so clock drift and other GPU users hit all of them alike."""
    res = {}

    def sample(m, key, names):
        m.call("render.profile_frame", frames=1, warmup_frames=30)
        for _ in range(a.samples):
            r = m.call("render.profile_frame", frames=1, warmup_frames=1)
            t = {k: sum(p["gpu_time_ms"] for p in r["passes"] if k in p["pass_name"]) for k in names}
            for k, v in {**t, "sum": sum(t.values()), "gpu_total": r["total_gpu_ms"]}.items():
                res.setdefault(key, {}).setdefault(k, []).append(v)

    grass = ["grass_generate", "grass_gbuffer"]
    base = {"density_per_m2": 170, "radius_m": 55, "patch_coverage": 0.92, "min_height_m": 0.18, "max_height_m": 0.46,
            "width_m": 0.012, "clump_size_m": 0.6, "patch_size_m": 12, "max_blades": 800000}
    colors = {"root_ground_inherit": 0.6, "macro_strength": 0.45, "macro_scale_m": 9, "backlight": 0.7}
    m = Mcp(a, DEMO)
    m.call("render.profile_frame", frames=200, warmup_frames=200)
    for _ in range(a.rounds):
        for key, extra in (("grass_old_look", {}), ("grass_all_colour_features", colors),
                           ("grass_all_features", {**colors, "tip_taper": 0.7, "rest_lean": 0.12, "clump_tightness": 0.1})):
            m.call("grass.set", reset=True, params={**base, **extra})
            sample(m, key, grass)
        for b in BIOMES:
            m.call("grass.set", preset=b)
            sample(m, "preset_" + b, grass)
            res["preset_" + b]["blades"] = [sum(m.call("grass.get")[k] for k in ("near_blades", "far_blades"))]
    m.close()
    m = Mcp(a, a.scene or DEMO)
    lens_ = ["PostFx_LensDroplets", "PostFx_TonemapAgX"]
    m.call("weather.set", state="rain", intensity=1.0, transition_s=0)
    m.call("camera.lens", enabled=True)
    m.step(300)
    m.call("render.profile_frame", frames=200, warmup_frames=200)
    for _ in range(a.rounds):
        m.call("camera.lens", enabled=False)
        sample(m, "lens_off", lens_)
        m.call("camera.lens", enabled=True)
        m.step(300)
        sample(m, "lens_rain", lens_)
        m.call("camera.splash", kind="water", intensity=1.0)
        m.call("camera.splash", kind="dust", intensity=1.0)
        sample(m, "lens_rain_splash_dust", lens_)
    m.close()
    print(f"median (p25-p75) ms, {a.rounds} rounds x {a.samples} frames, {m.w}x{m.h}")
    for k, v in res.items():
        print(f"{k:28s}", "  ".join(f"{n} {statistics.median(x):.3f}" + (
            f" ({statistics.quantiles(x, n=4)[0]:.3f}-{statistics.quantiles(x, n=4)[2]:.3f})" if len(x) > 3 else "")
            for n, x in v.items()))


def zero(a):
    import hashlib
    for scene, cam in ((DEMO, "cam"), (D12, "review_cam"), (D12, "player")):
        m = Mcp(a, scene, 1280, 720)
        m.step(10)
        p = os.path.join(a.tmp, f"zero_{a.tag}_{os.path.basename(scene).split('.')[0]}_{cam}.png")
        m.shot(p, cam)
        m.close()
        print(os.path.basename(p), hashlib.sha256(open(p, "rb").read()).hexdigest()[:16])


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["biomes", "lens", "bench", "zero"])
    ap.add_argument("--exe", default=os.path.join(REPO, "build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe"))
    ap.add_argument("--cwd", default=REPO)
    ap.add_argument("--out", default=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_h_shots"))
    ap.add_argument("--tmp", default=os.path.join(os.environ["TEMP"], "yr_hb_out"))
    ap.add_argument("--scene", default="", help="path, or demo")
    ap.add_argument("--camera", default="")
    ap.add_argument("--rounds", type=int, default=5)
    ap.add_argument("--samples", type=int, default=30)
    ap.add_argument("--tag", default="new")
    a = ap.parse_args()
    if a.scene == "demo":
        a.scene = DEMO
    os.makedirs(a.out, exist_ok=True)
    os.makedirs(a.tmp, exist_ok=True)
    globals()[a.what](a)
