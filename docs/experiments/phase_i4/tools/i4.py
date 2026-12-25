"""Phase I-4 captures, off = 0 px proof and GPU timings over the engine MCP (release player).
   python -P i4.py shots|ui|zero|bench --exe player.exe [--base old_player.exe] [--out dir]
shots: before / after of every effect   ui: lobby backdrop, UI dissolve   zero: old build vs new build
bench: 1080p GPU ms per effect, on / off interleaved"""
import argparse
import hashlib
import json
import os
import statistics
import subprocess
import tempfile

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
DEMO = os.path.join(REPO, "samples", "fx", "fx_showcase.yun.scene.json")
SCENES = {
    "fx_showcase": DEMO,
    "arena": os.path.join(REPO, "samples", "03_vertical_slice", "scenes", "arena.yun.scene.json"),
    "pbr_gallery": os.path.join(REPO, "samples", "01_pbr_gallery", "pbr_spheres.yun.scene.json"),
    "grass_demo": os.path.join(REPO, "samples", "grass", "biome_demo.yun.scene.json"),
    "skyline_pose": os.path.join(REPO, "samples", "skyline42", "skyline42_pose.yun.scene.json"),
}


class Mcp:
    def __init__(self, exe, scene, w=1920, h=1080, validation=False):
        cmd = [exe, "--mcp", "--scene", scene, "--width", str(w), "--height", str(h)]
        if not validation:
            cmd.append("--no-validation")
        self.w, self.h, self.n = w, h, 0
        self.log = tempfile.TemporaryFile("w+", encoding="utf-8")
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
            raise RuntimeError("player exited: " + self.log.read()[-2000:])
        return json.loads(line)

    def call(self, tool, **args):
        r = self.rpc("tools/call", {"name": tool, "arguments": args})
        if "error" in r or r["result"].get("isError"):
            raise RuntimeError(f"{tool}: {json.dumps(r, ensure_ascii=False)[:600]}")
        return json.loads(r["result"]["content"][0]["text"])

    def shot(self, out, camera="", frames=24):
        with tempfile.TemporaryDirectory(prefix="i4_aov_") as d:
            self.call("render.capture_aov", camera_entity=camera, width=self.w, height=self.h, aovs=["lit"],
                      output_dir=d, frames=frames)
            src = [os.path.join(d, f) for f in os.listdir(d) if "lit" in f and f.endswith(".png")]
            with open(src[0], "rb") as f, open(out, "wb") as g:
                g.write(f.read())
        print(os.path.basename(out), flush=True)

    def surface(self, entity, **k):
        return self.call("surface_fx.set", entity=entity, **k)

    def step(self, n):
        self.call("sim.step", steps=n, fixed_dt=1 / 60)

    def close(self):
        self.p.stdin.close()
        self.p.wait(30)
        self.log.seek(0)
        lines = [x for x in self.log.read().splitlines() if "validation" in x.lower()]
        print("validation lines in the log:", len(lines), *lines[:3])


def pixels(path):
    from PIL import Image
    return Image.open(path).convert("RGB").tobytes()


def shots(a):
    m = Mcp(a.exe, DEMO, validation=True)
    out = lambda n: os.path.join(a.out, f"i4_{n}.png")
    want = lambda n: not a.only or any(n.startswith(o) for o in a.only.split(","))
    m.step(2)
    clear = lambda *es: [m.surface(e, remove=True) for e in es]
    if want("dissolve"):
        m.shot(out("dissolve_before"), "CamObjects")
        m.surface("Vase", preset="burn_away", dissolve={"progress": 0.45})
        m.surface("Crate", preset="hologram_build", dissolve={"progress": 0.5})
        m.surface("Android", preset="stealth_cloak", dissolve={"progress": 0.55})
        m.shot(out("dissolve_after"), "CamObjects")
        clear("Vase", "Crate")
        m.surface("Android", dissolve={"progress": 1.0})
        m.shot(out("dissolve_cloak_full"), "CamObjects")
        clear("Android")
    if want("reveal"):
        m.shot(out("reveal_before"))
        m.call("screen_fx.set", preset="scan_reveal", reveal={"progress": 0.5})
        m.shot(out("reveal_scan"))
        m.call("screen_fx.set", remove=True)
        m.call("screen_fx.set", preset="ink_wipe", reveal={"progress": 0.5})
        m.shot(out("reveal_ink"))
        m.call("screen_fx.set", remove=True)
    if want("refraction"):
        m.shot(out("refraction_before"))
        m.call("screen_fx.shockwave", entity="Crate", radius=3.5, strength=1.0, progress=0.35)
        m.shot(out("refraction_shockwave"))
        m.call("screen_fx.shockwave", clear=True)
        for p in ("underwater", "heat_haze", "frosted_panel"):
            m.call("screen_fx.set", preset=p, **({"distortion": {"rect": [0.3, 0.2, 0.7, 0.8]}} if p == "frosted_panel" else {}))
            m.shot(out("refraction_" + p))
            m.call("screen_fx.set", remove=True)
        m.call("screen_fx.hold", progress=0.9)
        m.step(40)
        m.shot(out("refraction_hold"))
        m.call("screen_fx.hold", progress=0)
        m.step(120)
        m.call("screen_fx.set", preset="ripple_transition")
        m.call("screen_fx.transition", progress=0.5)
        m.call("scene.patch", patch=[{"op": "replace", "path": "/entities/4/components/DirectionalLight/color", "value": [1.0, 0.35, 0.15]}])
        m.shot(out("refraction_transition"))
        m.call("scene.patch", patch=[{"op": "replace", "path": "/entities/4/components/DirectionalLight/color", "value": [1.0, 0.94, 0.86]}])
        m.call("screen_fx.set", remove=True)
    if want("fluid"):
        m.shot(out("fluid_before_shield"), "CamShield")
        m.shot(out("fluid_before_portal"), "CamPortal")
        m.surface("Shield", preset="energy_shield")
        m.surface("Portal", preset="portal")
        m.step(20)
        m.shot(out("fluid_after_shield"), "CamShield")
        m.shot(out("fluid_after_portal"), "CamPortal")
        for v in (0.0, 1.0):
            m.surface("Portal", fluid={"viscosity": v})
            m.shot(out(f"fluid_viscosity_{int(v)}"), "CamPortal")
        m.surface("Portal", preset="smoke_wall")
        m.shot(out("fluid_smoke"), "CamPortal")
        clear("Shield", "Portal")
    if want("see"):  # a wall panel hides the android from this camera
        m.shot(out("see_before"), "CamBehind")
        m.surface("Android", preset="xray_silhouette")
        m.shot(out("see_xray"), "CamBehind")
        clear("Android")
        m.surface("Screen", preset="wall_cutaway", dissolve={"target": "Android", "radius_m": 0.9})
        m.shot(out("see_cutaway"), "CamBehind")
        clear("Screen")
    clear("Vase", "Crate", "Android", "Shield", "Portal")
    print(json.dumps(m.call("screen_fx.get"))[:200])
    m.close()


def ui(a):
    m = Mcp(a.exe, SCENES["arena"], validation=True)
    out = lambda n: os.path.join(a.out, f"i4_ui_{n}.png")
    m.call("flow.status", enable=True, initial_screen="title", width=1920, height=1080)
    for _ in range(4):
        m.call("flow.update", dt=0.25)  # ends the focus colour transition

    def shot(n):
        r = m.call("ui.capture_screen", path=out(n), width=1920, height=1080)
        print(n, "validation errors", r.get("validation_errors"))

    shot("lobby_before")
    m.call("screen_fx.set", preset="lobby_fluid")
    shot("lobby_after")
    m.call("screen_fx.set", preset="ui_dissolve", reveal={"progress": 0.5})
    shot("dissolve")
    m.call("screen_fx.set", remove=True)
    shot("lobby_off_again")
    a_px, b_px = pixels(out("lobby_before")), pixels(out("lobby_off_again"))
    print("off again vs before, largest channel step (per-frame noise):", max(abs(x - y) for x, y in zip(a_px, b_px)))
    os.remove(out("lobby_off_again"))
    m.close()


def zero(a):
    """Same scenes and frames in the build before Phase I-4 and in this one, effects at their defaults.
    --repeat: a scene with GPU-order noise (grass atomics) gives several images; both builds then have to
    produce the same ones."""
    from PIL import Image, ImageChops
    res = {}
    with tempfile.TemporaryDirectory(prefix="i4_zero_") as d:
        for name, scene in SCENES.items():
            if a.only and name not in a.only.split(","):
                continue
            found = {"base": {}, "new": {}}
            for i in range(a.repeat):
                for tag, exe in (("base", a.base), ("new", a.exe)):
                    m = Mcp(exe, scene)
                    p = os.path.join(d, f"{name}_{tag}{i}.png")
                    m.shot(p)
                    m.close()
                    found[tag].setdefault(hashlib.sha256(pixels(p)).hexdigest()[:16], p)
            best = None
            for x in found["base"].values():
                for y in found["new"].values():
                    diff = ImageChops.difference(Image.open(x).convert("RGB"), Image.open(y).convert("RGB")).tobytes()
                    n = sum(1 for k in range(0, len(diff), 3) if diff[k] or diff[k + 1] or diff[k + 2])
                    best = n if best is None else min(best, n)
            res[name] = {"differing_px": best, "images_base": list(found["base"]), "images_new": list(found["new"]), "runs": a.repeat}
            print(name, json.dumps(res[name]), flush=True)
    return res


CASES = {  # name: (camera, on, off)
    "dissolve_3_objects": ("CamObjects", lambda m: (m.surface("Vase", preset="burn_away", dissolve={"progress": 0.45}),
                                                    m.surface("Crate", preset="hologram_build", dissolve={"progress": 0.5}),
                                                    m.surface("Android", preset="burn_away", dissolve={"progress": 0.5}))),
    "cloak_android": ("CamObjects", lambda m: m.surface("Android", preset="stealth_cloak", dissolve={"progress": 1.0})),
    "screen_reveal_scan": ("", lambda m: m.call("screen_fx.set", preset="scan_reveal", reveal={"progress": 0.5})),
    "screen_reveal_ink": ("", lambda m: m.call("screen_fx.set", preset="ink_wipe", reveal={"progress": 0.5})),
    "shockwave_1_ring": ("", lambda m: m.call("screen_fx.shockwave", progress=0.35, strength=1.0)),
    "heat_haze": ("", lambda m: m.call("screen_fx.set", preset="heat_haze")),
    "underwater": ("", lambda m: m.call("screen_fx.set", preset="underwater")),
    "transition_half": ("", lambda m: (m.call("screen_fx.set", preset="ripple_transition"), m.call("screen_fx.transition", progress=0.5))),
    "fluid_backdrop": ("", lambda m: m.call("screen_fx.set", preset="lobby_fluid")),
    "fluid_shield_and_portal": ("CamShield", lambda m: (m.surface("Shield", preset="energy_shield"), m.surface("Portal", preset="portal"))),
}


def bench(a):
    """Sum of the passes an effect can touch, per frame; medians over frames, on and off interleaved."""
    m = Mcp(a.exe, DEMO)
    samples = {}

    def off():
        for e in ("Vase", "Crate", "Android", "Shield", "Portal"):
            m.surface(e, remove=True)
        m.call("screen_fx.set", remove=True)

    def camera(name):
        for i, c in enumerate(("Cam", "CamObjects", "CamShield", "CamPortal")):
            m.call("scene.patch", patch=[{"op": "replace", "path": f"/entities/{i}/components/Camera/primary", "value": c == (name or "Cam")}])

    def sample(key):
        m.call("render.profile_frame", frames=1, warmup_frames=20)
        for _ in range(a.samples):
            r = m.call("render.profile_frame", frames=1, warmup_frames=1)
            row = samples.setdefault(key, {})
            for p in r["passes"]:
                row.setdefault(p["pass_name"], []).append(p["gpu_time_ms"])
            row.setdefault("TOTAL", []).append(r["total_gpu_ms"])

    m.call("render.profile_frame", frames=200, warmup_frames=100)
    for _ in range(a.rounds):
        for key, (cam, on) in CASES.items():
            if a.only and key not in a.only.split(","):
                continue
            camera(cam)
            off()
            sample((key, "off"))
            on(m)
            sample((key, "on"))
    med = lambda v: statistics.median(v) if v else 0.0
    res = {}
    for key in CASES:
        if (key, "on") not in samples:
            continue
        on, offs = samples[(key, "on")], samples[(key, "off")]
        delta = {p: round(med(on.get(p, [])) - med(offs.get(p, [])), 3) for p in {*on, *offs} if p != "TOTAL"}
        res[key] = {"total_off_ms": round(med(offs["TOTAL"]), 3), "total_on_ms": round(med(on["TOTAL"]), 3),
                    "passes": {p: d for p, d in sorted(delta.items(), key=lambda x: -abs(x[1])) if abs(d) >= 0.01}}
        print(key, json.dumps(res[key]), flush=True)
    m.close()
    return res


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["shots", "ui", "zero", "bench"])
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe"))
    ap.add_argument("--base")
    ap.add_argument("--out", default=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_i_shots"))
    ap.add_argument("--json")
    ap.add_argument("--only", default="")
    ap.add_argument("--repeat", type=int, default=1)
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--samples", type=int, default=12)
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    args.exe, args.base = os.path.abspath(args.exe), args.base and os.path.abspath(args.base)
    result = globals()[args.mode](args)
    if args.json and result:
        with open(args.json, "w", encoding="utf-8", newline="\n") as f:
            json.dump(result, f, indent=1)
