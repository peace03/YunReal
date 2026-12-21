# Item 213 (Phase E3) measurements on the release player through MCP (scenes from e3_scenes.py):
#   1. terrain: 8-layer splat maps vs 32-layer control map - terrain_gbuffer GPU ms and frame p50 per
#      view (alternating sessions, best of rounds), terrain VRAM (player log), lit / albedo captures;
#   2. voxel: streaming (chunks per LOD, triangles, worker ms, collider ms, VRAM), frame p50 with the
#      volume vs disabled (render + physics delta) and vs the clipmap heightfield, sphere edits while
#      rendering (edit -> commit wall time, per chunk worker ms, main-thread ms, hitches, frame p99),
#      seam audit after the edits, captures (lit, LOD colors, carved close-up).
#   python -P docs/experiments/phase_e3/tools/e3_measure.py [--rounds 3]
# Raw: results/e3_measure.json, shots: shots/ (+ %LOCALAPPDATA%/YunReal/phase_e3_shots).
import argparse
import json
import os
import re
import shutil
import sys

from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -P drops the script folder
from mcp_session import E3, Session  # noqa: E402

OUT = os.path.join(E3, "out")
SCENES = os.path.join(OUT, "scenes")
SHOTS = os.path.join(E3, "shots")
SHOT_COPY = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_e3_shots")
TERRAIN_VIEWS = ("Cam", "CamNear")
VOXEL_INDEX = 3  # entities[3] = Caves in voxel.yun.scene.json


def scene(name):
    return os.path.join(SCENES, f"{name}.yun.scene.json")


def pass_ms(report, name):
    return sum(p["gpu_time_ms"] for p in report["passes"] if p["pass_name"] == name)


def pass_tris(report, name):
    return sum(p.get("triangles", 0) for p in report["passes"] if p["pass_name"] == name)


def pass_prefix_ms(report, prefix):
    return sum(p["gpu_time_ms"] for p in report["passes"] if p["pass_name"].startswith(prefix))


def frame_stats(report):
    keys = ("p50_ms", "p95_ms", "p99_ms", "max_ms", "hitch_count", "total_gpu_ms", "vram_usage_mb")
    return {k: report[k] for k in keys if k in report}


def terrain_vram(log):
    with open(log, encoding="utf-8", errors="replace") as f:
        hits = re.findall(r"Terrain GPU textures: ([\d.]+) MiB \(layer arrays ([\d.]+) MiB", f.read())
    return {"total_mib": float(hits[-1][0]), "layer_arrays_mib": float(hits[-1][1])} if hits else {}


def label(src, text, dst):
    img = Image.open(src).convert("RGB")
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, 12 + 9 * len(text), 30], fill=(0, 0, 0))
    d.text((8, 8), text, fill=(255, 255, 255))
    os.makedirs(SHOTS, exist_ok=True)
    img.save(os.path.join(SHOTS, dst), quality=90)
    os.makedirs(SHOT_COPY, exist_ok=True)
    shutil.copy2(os.path.join(SHOTS, dst), os.path.join(SHOT_COPY, dst))


def capture(s, tag, cam, aovs=("lit",), frames=48):
    out_dir = os.path.join(OUT, "cap", tag, cam)
    s.call("render.capture_aov", {"width": 1920, "height": 1080, "aovs": list(aovs), "frames": frames,
                                  "camera_entity": cam, "output_dir": out_dir.replace("\\", "/")})
    return out_dir


def measure_terrain(name, rounds_out, capture_shots):
    """Timing session (no validation layer: its per-call CPU cost would swamp the frame); the first
    round adds a validation-on capture session (validation errors + shots)."""
    log = os.path.join(OUT, f"{name}.log")
    res = {}
    with Session(scene(name), log, validation=False) as s:
        for cam in TERRAIN_VIEWS:
            best = None
            for _ in range(3):
                r = s.call("render.profile_frame", {"frames": 120, "camera_entity": cam})
                g = pass_ms(r, "terrain_gbuffer")
                if best is None or g < best["terrain_gbuffer_ms"]:
                    best = {"terrain_gbuffer_ms": g, "terrain_shadow_ms": pass_prefix_ms(r, "terrain_shadow_"),
                            **frame_stats(r)}
            res[cam] = best
    res["vram"] = terrain_vram(log)
    if capture_shots:
        with Session(scene(name), os.path.join(OUT, f"{name}_cap.log")) as s:
            for cam in TERRAIN_VIEWS:
                d = capture(s, name, cam, ("lit", "albedo"))
                for aov in ("lit", "albedo"):
                    label(os.path.join(d, f"{aov}.png"), f"{name} {cam} {aov}", f"e3_{name}_{cam.lower()}_{aov}.jpg")
            res["validation_errors"] = s.validation_errors()
    rounds_out.append(res)
    return res


def status(s, **kw):
    return s.call("voxel.status", kw)


def settle(s, cam=None, limit=200):
    """Renders (from `cam`: the voxel LOD follows the rendering camera) until the volume is idle."""
    st = status(s)
    for _ in range(limit):
        if st.get("active") and not st["busy"] and st["drawn"] == st["shown_chunks"] and st["set_swaps"] > 0:
            return st
        args = {"frames": 4, "warmup_frames": 0}
        if cam:
            args["camera_entity"] = cam
        s.call("render.profile_frame", args)
        st = status(s)
    raise SystemExit(f"voxel volume did not settle: {st}")


def patch(s, path, value):
    s.call("scene.patch", {"patch": [{"op": "replace", "path": path, "value": value}]})


def frame_row(r):
    return {**frame_stats(r), "gbuffer_ms": pass_ms(r, "pbr_gbuffer"), "csm_ms": pass_prefix_ms(r, "csm_cascade_"),
            "terrain_gbuffer_ms": pass_ms(r, "terrain_gbuffer"), "terrain_shadow_ms": pass_prefix_ms(r, "terrain_shadow_"),
            "gbuffer_triangles": pass_tris(r, "pbr_gbuffer"), "terrain_triangles": pass_tris(r, "terrain_gbuffer")}


def voxel_state(s, voxel, ground):
    patch(s, f"/entities/{VOXEL_INDEX}/components/VoxelVolume/enabled", voxel)
    patch(s, "/entities/4/components/Terrain/visible", ground)
    s.call("render.profile_frame", {"frames": 2, "warmup_frames": 0})
    if voxel:
        settle(s)


def measure_voxel_timing(rounds):
    """No validation layer. Frame cost of the voxel ground vs nothing vs the clipmap heightfield at the
    same view (alternating), then ten sphere edits while rendering."""
    out = {}
    with Session(scene("voxel"), os.path.join(OUT, "voxel.log"), validation=False) as s:
        s.call("render.profile_frame", {"frames": 2, "warmup_frames": 0})
        out["stream"] = settle(s)
        states = {"voxel": (True, False), "none": (False, False), "clipmap": (False, True)}
        rows = {k: [] for k in states}
        for _ in range(rounds):
            for k, (v, g) in states.items():
                voxel_state(s, v, g)
                rows[k].append(frame_row(s.call("render.profile_frame", {"frames": 240})))
        out["frames"] = rows
        voxel_state(s, True, False)
        s.call("render.profile_frame", {"frames": 4, "warmup_frames": 0})  # bodies re-created after the patch
        out["edits"], out["after_edits"] = run_edits(s)
    return out


def run_edits(s):
    """Edits while rendering: each queued asynchronously, then 30 frames rendered."""
    status(s, reset_timings=True)
    edits = []
    # Within the LOD0 chunks (the collider ring around the camera) in front of CamNear.
    points = [(-6, 30), (-2, 32), (2, 31), (6, 29), (0, 26), (-4, 24), (4, 24), (8, 27), (-8, 27), (0, 34)]
    for i, (x, z) in enumerate(points):
        op = "add" if i >= 8 else "remove"
        st = s.call("voxel.edit", {"op": op, "radius_m": 2.0, "center": [x, 0, z], "snap_to_surface": True})
        center = st["edit_center"]
        r = s.call("render.profile_frame", {"frames": 30, "warmup_frames": 0})
        st = status(s)
        edits.append({"op": op, "center": center, "committed": st["edits_committed"], "chunks": st["last_edit_chunks"],
                      "worker_ms": st["last_edit_worker_ms"],
                      **{k: r[k] for k in ("p50_ms", "p99_ms", "max_ms", "hitch_count") if k in r}})
    settle(s)
    return edits, status(s, seam_audit=True)


def measure_voxel_capture():
    """Validation on: streaming, edits, seam audit, captures; validation error count."""
    out = {}
    with Session(scene("voxel"), os.path.join(OUT, "voxel_cap.log")) as s:
        s.call("render.profile_frame", {"frames": 2, "warmup_frames": 0})
        settle(s)
        d = capture(s, "voxel", "Cam")
        label(os.path.join(d, "lit.png"), "voxel Cam lit (before edits)", "e3_voxel_cam_lit.jpg")
        d = capture(s, "voxel", "CamNear")
        label(os.path.join(d, "lit.png"), "voxel CamNear lit (before edits)", "e3_voxel_camnear_lit_before.jpg")
        patch(s, f"/entities/{VOXEL_INDEX}/components/VoxelVolume/debug_lod_colors", True)
        d = capture(s, "voxel_lod", "Cam")
        label(os.path.join(d, "lit.png"), "voxel LOD colors (LOD0 red, LOD1 green, LOD2 blue)", "e3_voxel_cam_lod_colors.jpg")
        patch(s, f"/entities/{VOXEL_INDEX}/components/VoxelVolume/debug_lod_colors", False)
        voxel_state(s, False, True)
        d = capture(s, "voxel_clipmap", "Cam")
        label(os.path.join(d, "lit.png"), "same view: clipmap heightfield Terrain (existing path)", "e3_voxel_cam_clipmap.jpg")
        voxel_state(s, True, False)
        s.call("render.profile_frame", {"frames": 4, "warmup_frames": 0})
        out["edits"], out["after_edits"] = run_edits(s)
        d = capture(s, "voxel_after", "CamNear")
        label(os.path.join(d, "lit.png"), "voxel CamNear lit (after 8 removes + 2 adds, r = 2 m)",
              "e3_voxel_camnear_lit_after.jpg")
        out["physics"] = s.call("physics.stats", {}, check=False)
        out["validation_errors"] = s.validation_errors()
    return out


def measure_overlay(rounds):
    """The 8-layer terrain with a voxel rock mass (overlay volume, PLAN 2.2): Rock on / off at CamNear."""
    out = {"on": [], "off": []}
    with Session(scene("terrain_overlay"), os.path.join(OUT, "overlay.log"), validation=False) as s:
        s.call("render.profile_frame", {"frames": 2, "warmup_frames": 0, "camera_entity": "CamNear"})
        out["stream"] = settle(s, "CamNear")
        for _ in range(rounds):
            out["on"].append(frame_row(s.call("render.profile_frame", {"frames": 240, "camera_entity": "CamNear"})))
            patch(s, "/entities/4/components/VoxelVolume/enabled", False)
            out["off"].append(frame_row(s.call("render.profile_frame", {"frames": 240, "camera_entity": "CamNear"})))
            patch(s, "/entities/4/components/VoxelVolume/enabled", True)
            s.call("render.profile_frame", {"frames": 2, "warmup_frames": 0, "camera_entity": "CamNear"})
            settle(s, "CamNear")
    with Session(scene("terrain_overlay"), os.path.join(OUT, "overlay_cap.log")) as s:
        s.call("render.profile_frame", {"frames": 2, "warmup_frames": 0, "camera_entity": "CamNear"})
        settle(s, "CamNear")
        d = capture(s, "overlay", "CamNear")
        label(os.path.join(d, "lit.png"), "clipmap terrain + voxel rock overlay (blob r = 14 m)", "e3_overlay_camnear_lit.jpg")
        out["validation_errors"] = s.validation_errors()
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    only = set(filter(None, a.only.split(",")))
    result = {}
    if not only or "terrain" in only:
        splat, control = [], []
        for i in range(a.rounds):  # alternate sessions so GPU clock drift hits both
            measure_terrain("terrain_splat8", splat, i == 0)
            measure_terrain("terrain_control32", control, i == 0)
        result["terrain"] = {"splat8": splat, "control32": control}
    if not only or "voxel" in only:
        result["voxel"] = measure_voxel_timing(a.rounds)
        result["voxel_capture"] = measure_voxel_capture()
    if not only or "overlay" in only:
        result["overlay"] = measure_overlay(a.rounds)
    os.makedirs(os.path.join(E3, "results"), exist_ok=True)
    path = os.path.join(E3, "results", "e3_measure.json" if not only else f"e3_measure_{'_'.join(sorted(only))}.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=1)
    print("wrote", path)


if __name__ == "__main__":
    main()
