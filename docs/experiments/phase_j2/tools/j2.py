"""Phase J-2 bodies, pose sheet and timings over the engine MCP (headless, no window).
   python -P j2.py make  --exe player.exe    solve the bodies, condition them, retarget the android's clips
   python -P j2.py sheet --exe player.exe --out dir [--validation]
   python -P j2.py perf  --exe player.exe    1080p: empty scene, 4 androids, 4 MHR bodies
Work files (derived from the MHR model data) stay in build/phase_j2, which git ignores."""
import argparse
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_j1", "tools"))
from j1 import Mcp  # noqa: E402

WORK = os.path.join(REPO, "build", "phase_j2")
ANDROID = "../../samples/skyline42/characters/skyline_android"
BODIES = ["tall_slim", "athletic", "curvy", "short_heavy"]
CLIPS = ["idle", "walk", "reach", "qa_deep_squat", "qa_cross_twist"]
# (label, clip on the MHR bodies, clip on the android, seconds)
POSES = [("idle", "rt_idle", "idle", 0.5), ("walk 0.10 s", "rt_walk", "walk", 0.10), ("walk 0.40 s", "rt_walk", "walk", 0.40),
         ("reach 0.80 s", "rt_reach", "reach", 0.80), ("deep squat", "rt_qa_deep_squat", "qa_deep_squat", 0.0),
         ("cross twist", "rt_qa_cross_twist", "qa_cross_twist", 0.0)]


def scene(names, clip=None, android_clip=None, t=0.0, tag="scene", yaw=0.0):
    ents = [
        {"id": "Systems", "components": {"PostProcessVolume": {"bloom_enabled": False, "taa_enabled": True, "exposure_ev": 0.0, "gtao_radius": 0.5, "gtao_intensity": 1.0}}},
        {"id": "Sun", "components": {"Transform": {"position": [0, 20, 0], "rotation_euler_deg": [-42, -35, 0]},
                                     "DirectionalLight": {"color": [1.0, 0.95, 0.88], "intensity_lux": 16000.0, "cast_shadows": True}}},
        {"id": "Floor", "components": {"Transform": {"position": [0, -0.1, 0]}, "RigidBody": {"motion_type": "static", "mass": 0.0},
                                       "Collider": {"shape": "box", "half_extents": [8, 0.1, 8], "friction": 0.8}}},
        {"id": "FloorMesh", "components": {"Transform": {"position": [0, -0.1, 0], "scale": [16, 0.2, 16]},
                                           "MeshRenderer": {"mesh": "procedural://cube", "material": "../../samples/skyline42/materials/d1d_concrete.yun.mat.json", "cast_shadows": True, "visible": True}}},
        {"id": "Cam", "components": {"Transform": {"position": [0.0, 1.05, 7.6], "rotation_euler_deg": [-1.0, 0, 0]},
                                     "Camera": {"fov_deg": 18.5, "near_plane": 0.05, "far_plane": 60, "primary": True}}}]
    for i, n in enumerate(names):
        c = {"character": (ANDROID if n == "android" else f"characters/{n}") + ".character.json", "path": [], "loop": False, "speed_mps": 1.2,
             "lod": "full", "base_color": [0.62, 0.64, 0.67, 1.0] if n == "android" else [0.60, 0.40, 0.31, 1.0], "roughness": 0.55, "metallic": 0.0, "material": ""}
        play = android_clip if n == "android" else clip
        if play:
            c["pose_clip"], c["pose_time_s"] = play, t
        ents.append({"id": f"Body_{n}_{i}", "components": {"Transform": {"position": [(i - (len(names) - 1) / 2) * 0.98, 0, 0], "rotation_euler_deg": [0, yaw, 0]},
                                                       "SkinnedCharacter": c}})
    path = os.path.join(WORK, f"j2_{tag}.yun.scene.json")
    os.makedirs(WORK, exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        json.dump({"version": "1.0", "settings": {"fixed_dt": 0.016666668, "seed": 208, "gravity": [0.0, -9.81, 0.0]}, "entities": ents}, f)
    return path


def make(a):
    os.makedirs(os.path.join(WORK, "characters"), exist_ok=True)
    tool = os.path.join(REPO, "packs", "body", "tools", "mhr_body.py")
    jobs = [subprocess.Popen([sys.executable, "-P", tool, "make", "--out", os.path.join(WORK, b), "--preset", b]) for b in BODIES]
    if any([j.wait() for j in jobs]):
        raise SystemExit("mhr_body.py failed")
    keep = ("name", "vertices", "animation_joints", "deform_joints", "height_m", "arm_angle_before_deg", "truncated_vertices", "dropped_weight_max",
            "extreme_passed", "rig_qa_passed", "rig_qa_issues", "rig_qa_max_twist_volume_loss", "retargeted", "extreme_poses", "warnings")
    empty = scene([])

    def condition(b):
        m = Mcp(a.exe, empty, 640, 360, False)
        r = m.call("character.condition", source_path=f"{b}.source.json", output_dir="characters",
                   retarget=[{"source_path": ANDROID + ".glb", "clips": CLIPS}])
        m.close()
        return json.dumps({k: r.get(k) for k in keep})

    with ThreadPoolExecutor(4) as pool:
        print(*pool.map(condition, BODIES), sep="\n")


def sheet(a):
    from PIL import Image, ImageDraw, ImageFont
    names = ["android"] + BODIES

    def pose(job):
        i, (label, clip, android_clip, t) = job
        m = Mcp(a.exe, scene(names, clip, android_clip, t, f"pose{i}", a.yaw), 1600, 720, a.validation)
        out = os.path.join(a.out, f"j2_pose{i}{a.tag}.png")
        m.shot(out, "Cam", a.frames)
        st = m.call("character.status")
        if st["skipped"]:
            raise SystemExit(st["skip_error"])
        if a.validation:
            r = m.call("render.profile_frame", frames=1, warmup_frames=0)
            print(label, {k: v for k, v in r.items() if k.startswith("validation")})
        m.close()
        return label, out

    with ThreadPoolExecutor(2) as pool:
        rows = list(pool.map(pose, enumerate(POSES)))
    font = ImageFont.load_default(26)
    w, h, pad = 1600, 720, 44
    im = Image.new("RGB", (w, pad + len(rows) * h), (24, 24, 26))
    d = ImageDraw.Draw(im)
    for i, n in enumerate(names):
        d.text((w * (i + 0.5) / len(names), pad / 2), n if n != "android" else "android (clip source)", font=font, fill="white", anchor="mm")
    for i, (label, p) in enumerate(rows):
        with Image.open(p) as s:
            im.paste(s.convert("RGB"), (0, pad + i * h))
        d.text((14, pad + i * h + 12), label, font=font, fill="white", stroke_width=2, stroke_fill="black")
    im.save(os.path.join(a.out, f"j2_sheet{a.tag}.jpg"), quality=88)


def perf(a):
    for tag, names in (("none", []), ("android x4", ["android"] * 4), ("mhr x4", BODIES), ("mhr x1", BODIES[:1])):
        m = Mcp(a.exe, scene(names, "rt_walk", "walk", 0.4, "perf"), 1920, 1080, False)
        r = m.call("render.profile_frame", frames=240, warmup_frames=400)
        st = m.call("character.status")
        skin = sum(p["gpu_time_ms"] for p in r["passes"] if "character" in p["pass_name"])
        print(tag, "p50 %.2f p99 %.2f GPU %.2f CPU %.2f ms, VRAM %.0f MB, skinning GPU %.3f ms, animate %.3f ms, load %.0f ms, vertices %d" % (
            r["p50_ms"], r["p99_ms"], r["total_gpu_ms"], r["total_cpu_ms"], r["vram_usage_mb"], skin, st.get("animate_ms", 0), st.get("load_ms", 0), st.get("vertices_this_frame", 0)), flush=True)
        m.p.stdin.close()
        m.p.wait(60)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=["make", "sheet", "perf"])
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out", default=WORK)
    ap.add_argument("--tag", default="")
    ap.add_argument("--yaw", type=float, default=0.0)
    ap.add_argument("--frames", type=int, default=16)
    ap.add_argument("--validation", action="store_true")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    {"make": make, "sheet": sheet, "perf": perf}[args.what](args)
