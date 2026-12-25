"""Phase H-d captures and measurements over the engine MCP (release player).
   python -P hd.py build                 generate + save every variant scene into build/hd
   python -P hd.py shots [--only a,b]    captures (1080p PNG) into %LOCALAPPDATA%/YunReal/phase_hd_shots
   python -P hd.py repeat                self-similarity of a wall one sheet width apart, trim vs decor
   python -P hd.py bench [--runs 3]      draws, materials, VRAM, frame time; one fresh player per run
Variants (same seed-42 layout, lights, colliders):
  flat   existing level, the five untextured F3-A materials       multi  existing level, five textured 2K materials
  trim   one trim sheet (JPG)     trim_bc  same sheet as BC7/BC5 DDS     decor  trim + decals + surface_detail
  chk_multi / chk_trim: 64 px checker instead of the art (captures only), tinted per strip in chk_trim"""
import argparse
import json
import os
import statistics
import subprocess
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
WORK = os.path.join(REPO, "build", "hd")
SHEET_DIR = os.path.join(REPO, "samples", "trim_sheets", "industrial")
F3A = "docs/experiments/phase_f3a/materials/"
EMPTY = os.path.join(REPO, "docs", "experiments", "phase_h_d", "tools", "empty.yun.scene.json")
LEVEL = {"seed": 42, "room_count": 10, "loop_probability": 0.3, "ceiling_mode": "solid"}
VARIANTS = ["flat", "multi", "trim", "trim_bc", "decor"]
SLOTS = {"floor": "floor_panel", "wall": "wall_panel", "ceiling": "vent", "trim": "door_frame", "prop": "bolt_strip"}
# Extra cameras for the seed-42 layout: (position, pitch / yaw / roll, fov).
CAMERAS = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "cameras.json"), encoding="utf-8"))


class Mcp:
    def __init__(self, exe, scene, validation, w=1920, h=1080):
        cmd = [exe, "--mcp", "--scene", scene, "--width", str(w), "--height", str(h)]
        if not validation:
            cmd.append("--no-validation")
        os.makedirs(WORK, exist_ok=True)
        self.log = open(os.path.join(WORK, "stderr.log"), "w", encoding="utf-8")
        self.w, self.h, self.n = w, h, 0
        self.p = subprocess.Popen(cmd, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                  text=True, encoding="utf-8", bufsize=1)
        self.rpc("initialize", {})

    def rpc(self, method, params):
        self.n += 1
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.n, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError("player exited, see build/hd/stderr.log")
        return json.loads(line)

    def call(self, tool, **args):
        r = self.rpc("tools/call", {"name": tool, "arguments": args})
        if "error" in r or r["result"].get("isError"):
            raise RuntimeError(f"{tool}: {json.dumps(r, ensure_ascii=False)[:800]}")
        return json.loads(r["result"]["content"][0]["text"])

    def shot(self, out, camera, aov="lit", frames=32):
        d = out + "_aov"
        self.call("render.capture_aov", camera_entity=camera, width=self.w, height=self.h, aovs=[aov], output_dir=d,
                  frames=frames)
        src = [f for f in os.listdir(d) if aov in f and f.endswith(".png")]
        os.replace(os.path.join(d, src[0]), out)
        for f in os.listdir(d):
            os.remove(os.path.join(d, f))
        os.rmdir(d)

    def close(self):
        self.p.stdin.close()
        self.p.wait(60)
        self.log.close()


def write_json(path, doc):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, indent=1)


def make_multi_textures():
    """Five separate 2K material sets with the look of the matching strip: what the existing level needs for
    the same texture detail (one set per role, each box stretched over 0-1 UV as today)."""
    from PIL import Image
    d = os.path.join(WORK, "multi")
    os.makedirs(d, exist_ok=True)
    sheet = json.load(open(os.path.join(SHEET_DIR, "trim_sheet.json"), encoding="utf-8"))
    strips = {s["role"]: s for s in sheet["strips"]}
    for slot, role in SLOTS.items():
        s = strips[role]
        box = (0, round(s["v_min"] * 2048), 2048, round(s["v_max"] * 2048))
        for m in ("albedo", "normal", "orm"):
            img = Image.open(os.path.join(SHEET_DIR, f"industrial_{m}.jpg")).crop(box).resize((2048, 2048), Image.BICUBIC)
            img.save(os.path.join(d, f"{slot}_{m}.jpg"), quality=92)
        t = {k: {"path": f"{slot}_{v}.jpg"} for k, v in (("albedo", "albedo"), ("normal", "normal"),
                                                        ("metallic_roughness", "orm"), ("occlusion", "orm"))}
        write_json(os.path.join(d, f"{slot}.yun.mat.json"),
                   {"version": "1.0", "shader": "pbr_deferred", "scalars": {"metallic": 1.0, "roughness": 1.0}, "textures": t})


def make_bc_sheet(cli):
    d = os.path.join(WORK, "industrial_bc")
    os.makedirs(d, exist_ok=True)
    for m, fmt in (("albedo", "bc7-srgb"), ("normal", "bc5"), ("orm", "bc7")):
        dst = os.path.join(d, f"industrial_{m}.dds")
        if not os.path.exists(dst):
            subprocess.run([cli, "texture", "compress", os.path.join(SHEET_DIR, f"industrial_{m}.jpg"), "--out", dst,
                            "--format", fmt], check=True, stdout=subprocess.DEVNULL)
    for name in ("trim_sheet.json", "industrial.yun.mat.json"):
        text = open(os.path.join(SHEET_DIR, name), encoding="utf-8").read().replace(".jpg", ".dds")
        open(os.path.join(d, name), "w", encoding="utf-8", newline="\n").write(text)


def make_checkers():
    import numpy as np
    from PIL import Image
    y, x = np.mgrid[0:2048, 0:2048]
    cell = (((x // 64) + (y // 64)) % 2) * 0.55 + 0.35
    tints = {"wall_panel": (.75, .8, .9), "floor_panel": (.5, .55, .6), "vent": (.2, .8, .8), "baseboard": (.3, .35, .9),
             "door_frame": (1, .7, .1), "pipe": (.95, .35, .2), "bolt_strip": (.3, .85, .3), "bevel_edge": (.9, .3, .85)}
    img = np.repeat(cell[..., None], 3, 2)
    Image.fromarray((img * 255).astype("uint8")).save(os.path.join(WORK, "chk_multi.png"))
    for s in json.load(open(os.path.join(SHEET_DIR, "trim_sheet.json"), encoding="utf-8"))["strips"]:
        img[round(s["v_min"] * 2048):round(s["v_max"] * 2048)] *= tints[s["role"]]
    Image.fromarray((img * 255).astype("uint8")).save(os.path.join(WORK, "chk_trim.png"))
    for v in ("multi", "trim"):
        write_json(os.path.join(WORK, f"chk_{v}.yun.mat.json"),
                   {"version": "1.0", "shader": "pbr_deferred", "scalars": {"metallic": 0.0, "roughness": 0.8},
                    "textures": {"albedo": {"path": f"chk_{v}.png"}}})
        doc = json.load(open(os.path.join(WORK, f"{v}.yun.scene.json"), encoding="utf-8"))
        for e in doc["entities"]:
            mr = e["components"].get("MeshRenderer")
            if mr and "beacon" not in mr["material"]:
                mr["material"] = f"chk_{v}.yun.mat.json"
        write_json(os.path.join(WORK, f"chk_{v}.yun.scene.json"), doc)


def build(a):
    os.makedirs(WORK, exist_ok=True)
    make_multi_textures()
    make_bc_sheet(a.exe.replace("yunreal_player", "yunreal_cli"))
    pl = Mcp(a.exe, EMPTY, True)
    beacon = {"beacon_material": F3A + "beacon.yun.mat.json"}
    industrial = "samples/trim_sheets/industrial/trim_sheet.json"
    args = {
        "flat": {f"{s}_material": F3A + f"{s}.yun.mat.json" for s in SLOTS},
        "multi": {f"{s}_material": f"build/hd/multi/{s}.yun.mat.json" for s in SLOTS},
        "trim": {"trim_sheet": industrial},
        "trim_bc": {"trim_sheet": "build/hd/industrial_bc/trim_sheet.json"},
        "decor": {"trim_sheet": industrial, "trim_decals": 0.8, "surface_detail": 1.0},
    }
    out = {}
    for v in VARIANTS:
        path = os.path.join(WORK, f"{v}.yun.scene.json")
        extra = {"trim_mesh_path": os.path.join(WORK, f"{v}.glb")} if "trim_sheet" in args[v] else {}
        r = pl.call("level.generate_modular", **LEVEL, **beacon, **args[v], **extra, save_path=path)
        assert r["ok"] and r["all_nav_reachable"] and r["doorway_clear_count"] == r["doorway_total"], r
        out[v] = {k: r[k] for k in ("layout_hash", "entity_count", "scene_build_ms", "physics_bodies", "nav_polys",
                                    "floor_hits")} | {"trim": r.get("trim")}
        doc = json.load(open(path, encoding="utf-8"))
        for name, (pos, rot, fov) in CAMERAS.items():
            doc["entities"].append({"id": name, "name": name, "components": {
                "Transform": {"position": pos, "rotation_euler_deg": rot},
                "Camera": {"fov_deg": fov, "near_plane": 0.05, "far_plane": 300.0, "primary": False}}})
        write_json(path, doc)
    pl.close()
    make_checkers()
    write_json(os.path.join(REPO, "docs", "experiments", "phase_h_d", "results", "hd_build.json"), out)
    print(json.dumps(out, indent=1))


def shots(a):
    os.makedirs(a.out, exist_ok=True)
    for v in a.only.split(",") if a.only else ["flat", "multi", "trim", "decor"]:
        pl = Mcp(a.exe, os.path.join(WORK, f"{v}.yun.scene.json"), True)
        for cam in a.cams.split(",") if a.cams else ["MainCamera", "GoalCamera", *CAMERAS]:
            pl.shot(os.path.join(a.out, f"hd_{v}_{cam}.png"), cam)
        rep = pl.call("render.profile_frame", frames=1, warmup_frames=1)
        print(v, "validation_errors", rep["validation_errors"], "active", rep["validation_layer_active"], flush=True)
        pl.close()


def repeat(a):
    """Repetition of the far wall in hd_wall, lighting-free (albedo AOV): correlation of the wall with itself
    one sheet width (4 m = 436 px) further, at full detail and after a 16 px box filter (what is seen from afar)."""
    import numpy as np
    from PIL import Image
    out = {}
    for v in ("trim", "decor"):
        pl = Mcp(a.exe, os.path.join(WORK, f"{v}.yun.scene.json"), False)
        path = os.path.join(WORK, f"rep_{v}.png")
        pl.shot(path, "hd_wall", aov="albedo")
        pl.close()
        wall = np.asarray(Image.open(path).convert("L"), float)[392:700, 645:1535]
        left, right = wall[:, :-436], wall[:, 436:]
        def box(x):
            x = x[:x.shape[0] // 16 * 16, :x.shape[1] // 16 * 16]
            return x.reshape(x.shape[0] // 16, 16, -1, 16).mean((1, 3))
        out[v] = {"corr_full": round(float(np.corrcoef(left.ravel(), right.ravel())[0, 1]), 3),
                  "corr_16px": round(float(np.corrcoef(box(left).ravel(), box(right).ravel())[0, 1]), 3),
                  "mean_abs_diff_255": round(float(np.abs(left - right).mean()), 2)}
    print(json.dumps(out))
    write_json(os.path.join(REPO, "docs", "experiments", "phase_h_d", "results", "hd_repeat.json"), out)


def bench(a):
    keys = ["p50_ms", "p99_ms", "total_gpu_ms", "vram_usage_mb", "scene_draws", "scene_materials", "scene_instances"]
    rows = {v: [] for v in VARIANTS}
    for _ in range(a.runs):  # interleaved, so clocks and drift hit every variant alike
        for v in VARIANTS:
            pl = Mcp(a.exe, os.path.join(WORK, f"{v}.yun.scene.json"), False)
            r = pl.call("render.profile_frame", frames=300, warmup_frames=600)
            passes = {p["pass_name"]: (p["gpu_time_ms"], p["draw_calls"]) for p in r["passes"]}
            row = {k: r[k] for k in keys} | {"material_mb": r["material_texture_bytes"] / 2 ** 20,
                                             "draw_calls": sum(p["draw_calls"] for p in r["passes"]), "passes": passes}
            rows[v].append(row)
            print(v, {k: round(x, 2) for k, x in row.items() if k != "passes"}, flush=True)
            pl.close()
    med = {v: {k: round(statistics.median(r[k] for r in rs), 3) for k in rs[0] if k != "passes"} |
              {"p50_runs": [round(r["p50_ms"], 2) for r in rs], "p99_runs": [round(r["p99_ms"], 2) for r in rs],
               "passes": {n: [round(statistics.median(r["passes"].get(n, (0, 0))[i] for r in rs), 3) for i in (0, 1)]
                          for n in rs[0]["passes"]}} for v, rs in rows.items()}
    path = os.path.join(REPO, "docs", "experiments", "phase_h_d", "results", "hd_bench.json")
    write_json(path, {"runs": a.runs, "resolution": "1920x1080", "median": med})


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["build", "shots", "repeat", "bench"])
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player",
                                                  "yunreal_player.exe"))
    ap.add_argument("--out", default=os.path.join(os.environ.get("LOCALAPPDATA", "."), "YunReal", "phase_hd_shots"))
    ap.add_argument("--only", default="")
    ap.add_argument("--cams", default="")
    ap.add_argument("--runs", type=int, default=3)
    args = ap.parse_args()
    sys.exit({"build": build, "shots": shots, "repeat": repeat, "bench": bench}[args.cmd](args))
