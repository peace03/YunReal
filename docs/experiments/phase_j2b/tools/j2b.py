"""Phase J-2b: pose correctives, twist layer, joint limits, arm self-collision and UV checks (headless, no window).
   python -P j2b.py make  --exe player.exe            four bodies, conditioned with 1 and with 3 twist joints per bone
   python -P j2b.py sheet --exe player.exe --out dir  before / after sheet of the QA poses
   python -P j2b.py uv    --exe player.exe --out dir  checkerboard captures of the four bodies, front and back
   python -P j2b.py perf  --exe player.exe            1080p cost of each option on four bodies
Work files (derived from the MHR model data) stay in build/phase_j2b, which git ignores."""
import argparse
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_j2", "tools"))
import j2  # noqa: E402
from j1 import Mcp  # noqa: E402

WORK = os.path.join(REPO, "build", "phase_j2b")
j2.WORK = WORK
BODIES = j2.BODIES
CLIPS = ["idle", "walk", "reach", "qa_deep_squat", "qa_cross_twist", "qa_overhead_twist"]
NEW = {"pose_correctives": 1.0, "joint_limits": True, "self_collision": True}
POSES = [("deep squat", "rt_qa_deep_squat", 0.0), ("cross twist", "rt_qa_cross_twist", 0.0), ("overhead twist", "rt_qa_overhead_twist", 0.0),
         ("reach 0.80 s", "rt_reach", 0.8), ("walk 0.10 s", "rt_walk", 0.1)]


def make(a):
    os.makedirs(WORK, exist_ok=True)
    tool = os.path.join(REPO, "packs", "body", "tools", "mhr_body.py")

    def solve(b):
        subprocess.run([sys.executable, "-P", tool, "make", "--out", os.path.join(WORK, b), "--preset", b, "--uv", "--correctives", "--lod", str(a.lod)],
                       check=True, stdout=subprocess.DEVNULL)
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(solve, BODIES))
    empty = j2.scene([])

    def condition(job):
        b, twists = job
        m = Mcp(a.exe, empty, 640, 360, False)
        r = m.call("character.condition", source_path=f"{b}.source.json", output_dir=f"characters{twists}", twists_per_bone=twists,
                   retarget=[{"source_path": j2.ANDROID + ".glb", "clips": CLIPS}])
        m.close()
        return json.dumps({"twists": twists, **{k: r.get(k) for k in ("name", "vertices", "uv_seam_vertices", "deform_joints", "truncated_vertices",
                                                                      "dropped_weight_max", "rig_qa_max_twist_volume_loss", "rig_qa_issues", "warnings")}})
    with ThreadPoolExecutor(4) as pool:
        print(*pool.map(condition, [(b, t) for b in BODIES for t in (1, 3)]), sep="\n")


def scene(names, folder, clip, t, tag, yaw=0.0, options=None, material=""):
    path = j2.scene(names, clip, None, t, tag, yaw)
    with open(path, encoding="utf-8") as f:
        doc = json.load(f)
    for e in doc["entities"]:
        c = e["components"].get("SkinnedCharacter")
        if c:
            c["character"] = c["character"].replace("characters/", folder + "/")
            c["material"] = material
            c.update(options or {})
    with open(path, "w", encoding="utf-8") as f:
        json.dump(doc, f)
    return path


def capture(a, path, out):
    m = Mcp(a.exe, path, 1600, 720, a.validation)
    m.shot(out, "Cam", a.frames)
    st = m.call("character.status")
    if st["skipped"]:
        raise SystemExit(st["skip_error"])
    if a.validation:
        r = m.call("render.profile_frame", frames=1, warmup_frames=0)
        print({k: v for k, v in r.items() if k.startswith("validation")})
    m.close()
    return st


def join(rows, out, size=(1600, 720)):
    from PIL import Image, ImageDraw, ImageFont
    font, (w, h), pad = ImageFont.load_default(24), size, 40
    im = Image.new("RGB", (w, pad + len(rows) * h), (24, 24, 26))
    d = ImageDraw.Draw(im)
    for i, n in enumerate(BODIES):
        d.text((w * (0.5 + (i - 1.5) * 0.245), pad / 2), n, font=font, fill="white", anchor="mm")
    for i, (label, p) in enumerate(rows):
        with Image.open(p) as s:
            im.paste(s.convert("RGB"), (0, pad + i * h))
        d.text((14, pad + i * h + 12), label, font=font, fill="white", stroke_width=2, stroke_fill="black")
    im.save(out, quality=88)


def sheet(a):
    jobs = [(label, clip, t, new) for label, clip, t in POSES for new in (False, True)]

    def shoot(job):
        i, (label, clip, t, new) = job
        out = os.path.join(a.out, f"j2b_pose{i // 2}{'_after' if new else '_before'}{a.tag}.png")
        st = capture(a, scene(BODIES, "characters3" if new else "characters1", clip, t, f"pose{i}{a.tag}", a.yaw, NEW if new else None), out)
        if new:
            print(label, [(round(c["corrective_max_offset_m"] * 100, 2), c["limited_joints"], [round(x * 100, 1) for x in c["arm_depth_m"]],
                           [round(x, 1) for x in c["arm_turn_deg"]]) for c in sorted(st["list"], key=lambda c: c["entity"][-1])])
        return f"{label} - {'J-2b' if new else 'J-2'}", out
    with ThreadPoolExecutor(2) as pool:
        rows = list(pool.map(shoot, enumerate(jobs)))
    join(rows, os.path.join(a.out, f"j2b_sheet{a.tag}.jpg"))


def uv(a):
    from PIL import Image, ImageDraw
    os.makedirs(WORK, exist_ok=True)
    n, cell = 2048, 32
    im = Image.new("RGB", (n, n))
    d = ImageDraw.Draw(im)
    for y in range(n // cell):
        for x in range(n // cell):
            tint = (200 - x * 2, 90 + y * 2, 110 + x * 2)
            d.rectangle([x * cell, y * cell, x * cell + cell - 1, y * cell + cell - 1], fill=tint if (x + y) % 2 else (235, 235, 235))
    im.save(os.path.join(WORK, "checker.png"))
    with open(os.path.join(WORK, "checker.yun.mat.json"), "w", encoding="utf-8") as f:
        json.dump({"version": "1.0", "shader": "pbr_deferred", "scalars": {"metallic": 0.0, "roughness": 0.7}, "vectors": {"base_color": [1.0, 1.0, 1.0, 1.0]},
                   "textures": {"albedo": {"path": "checker.png", "color_space": "srgb"}}}, f)
    jobs = [("front", "", 0.0, 0.0), ("back", "", 180.0, 0.0), ("deep squat + correctives", "rt_qa_deep_squat", 0.0, 0.0)]

    def shoot(job):
        i, (label, clip, yaw, t) = job
        out = os.path.join(a.out, f"j2b_uv{i}{a.tag}.png")
        capture(a, scene(BODIES, "characters3", clip or None, t, f"uv{i}{a.tag}", yaw, NEW if clip else None, "checker.yun.mat.json"), out)
        return label, out
    with ThreadPoolExecutor(2) as pool:
        join(list(pool.map(shoot, enumerate(jobs))), os.path.join(a.out, f"j2b_uv_sheet{a.tag}.jpg"))


def perf(a):
    runs = [("J-2 (off)", "characters1", {}), ("3 twist joints", "characters3", {}), ("+ correctives", "characters3", {"pose_correctives": 1.0}),
            ("+ limits", "characters3", {"joint_limits": True}), ("+ self-collision", "characters3", {"self_collision": True}), ("all", "characters3", NEW)]
    for tag, folder, options in runs:
        # Walking on a small loop: a held pose would reuse the corrected surface.
        path = scene(BODIES, folder, None, 0.0, "perf", 0.0, options)
        with open(path, encoding="utf-8") as f:
            doc = json.load(f)
        for e in doc["entities"]:
            if "SkinnedCharacter" in e["components"]:
                x = e["components"]["Transform"]["position"][0]
                e["components"]["SkinnedCharacter"].update(path=[[x, 0, 0], [x, 0, 1.0], [x, 0, -1.0]], loop=True)
        with open(path, "w", encoding="utf-8") as f:
            json.dump(doc, f)
        m = Mcp(a.exe, path, 1920, 1080, False)
        r = m.call("render.profile_frame", frames=240, warmup_frames=300)
        st = m.call("character.status")
        skin = sum(p["gpu_time_ms"] for p in r["passes"] if "character" in p["pass_name"])
        print(tag, "| p50 %.2f p99 %.2f GPU %.2f CPU %.2f ms, VRAM %.0f MB, skinning GPU %.3f, animate %.3f, correctives %.3f, self-collision %.4f ms, load %.0f ms" % (
            r["p50_ms"], r["p99_ms"], r["total_gpu_ms"], r["total_cpu_ms"], r["vram_usage_mb"], skin, st["animate_ms"], st["correctives_ms"],
            sum(c["self_collision_ms"] for c in st["list"]), st["load_ms"]), flush=True)
        m.p.stdin.close()
        m.p.wait(60)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=["make", "sheet", "uv", "perf"])
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out", default=WORK)
    ap.add_argument("--tag", default="")
    ap.add_argument("--yaw", type=float, default=0.0)
    ap.add_argument("--lod", type=int, choices=[1, 3], default=1)
    ap.add_argument("--frames", type=int, default=16)
    ap.add_argument("--validation", action="store_true")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    {"make": make, "sheet": sheet, "uv": uv, "perf": perf}[args.what](args)
