# Item 211 (Phase E1) measurements on the release player through MCP (one session):
#   mesh.optimize on the in-repo meshes (ACMR/ATVR/overdraw before/after the loader, automatic LODs at
#   50 %/25 %, meshlets plain vs optimized, codec ratios, decode GB/s, glTF vs .yrscene load), and
#   noise.generate (512^2 FBm3 single thread, 2048^2 multi-thread, six configs as PNG).
# Then a LOD0/1/2 side-by-side capture (lit + normal) of the automatic LOD GLBs.
#   python -P docs/experiments/phase_e1/tools/e1_measure.py [--exe <yunreal_player.exe>]
# Raw responses: results/e1_measure.results.json, summary: results/e1_summary.json, shots: shots/.
import argparse
import json
import os
import shutil
import subprocess
import sys

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
E1 = os.path.dirname(HERE)  # docs/experiments/phase_e1
REPO = os.path.abspath(os.path.join(E1, "..", "..", ".."))
E1_REL = "docs/experiments/phase_e1"
OUT = os.path.join(E1, "out")  # git-ignored scratch
RUN = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_a", "tools", "mcp_run.py")
EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
SCENE = "samples/01_pbr_gallery/pbr_spheres.yun.scene.json"
SHOT_COPY = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_e1_shots")

MESHES = {
    "skyline_android": "samples/skyline42/characters/skyline_android.glb",
    "humanoid_a": "samples/rig/humanoid_a.glb",
    "stalker_body": "samples/upsilon/assets/meshes/stalker_body.glb",
    "pressure_door_frame": "samples/upsilon/assets/meshes/pressure_door_frame.glb",
    "valve_wheel": "samples/upsilon/assets/meshes/valve_wheel.glb",
    "terminal_console": "samples/upsilon/assets/meshes/terminal_console.glb",
}
LOD_SHOTS = ("skyline_android", "stalker_body")
CAP = 0.01
NOISE = {  # same configs as tests/unit/anim_vfx/test_noise_field.cpp (CPU == Slang within 1e-4)
    "opensimplex2_fbm3": {"seed": 1337, "frequency": 0.01, "fractal": "fbm", "octaves": 3},
    "opensimplex2s_ridged": {"seed": 9, "frequency": 0.03, "type": "opensimplex2s", "fractal": "ridged"},
    "perlin_fbm5": {"seed": 4, "frequency": 0.02, "type": "perlin", "fractal": "fbm", "octaves": 5},
    "cellular_distance": {"seed": 77, "frequency": 0.05, "type": "cellular"},
    "value_cubic_pingpong": {"seed": 3, "frequency": 0.04, "type": "value_cubic", "fractal": "ping_pong"},
    "value": {"seed": 5, "frequency": 0.08, "type": "value"},
}


def rel(path, scene=SCENE):
    """MCP paths resolve against the scene folder; turn a repo-relative path into one."""
    return os.path.relpath(os.path.join(REPO, path), os.path.dirname(os.path.join(REPO, scene))).replace("\\", "/")


def run_steps(name, steps, scene=SCENE, exe=EXE):
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, f"{name}.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(steps, f)
    subprocess.run([sys.executable, "-P", RUN, path, "--exe", exe, "--scene", scene,
                    "--log", os.path.join(OUT, f"{name}_stderr.log"), "--max-chars", "200"], cwd=REPO, check=True)
    with open(os.path.join(OUT, f"{name}.results.json"), encoding="utf-8") as f:
        res = json.load(f)
    bad = [r for r in res if r["error"]]
    if bad or len(res) != len(steps):
        raise SystemExit(f"{name}: {len(bad)} failed step(s), {len(res)}/{len(steps)} ran: {bad[:1]}")
    return [json.loads(r["text"]) for r in res]


def validation_errors(name):
    with open(os.path.join(OUT, f"{name}_stderr.log"), encoding="utf-8", errors="replace") as f:
        return sum(1 for line in f if "VUID" in line or "Validation Error" in line)


def summarize_mesh(r):
    m0 = r["meshes"]
    tri = sum(m["triangles"] for m in m0)
    def wavg(key, field):
        return sum(m[key][field] * m["triangles"] for m in m0) / max(tri, 1)
    lods = []
    for lvl in range(len(m0[0]["lods"])):
        t = sum(m["lods"][lvl]["triangles"] for m in m0)
        lods.append({"triangles": t, "ratio": t / max(tri, 1),
                     "measured_max": max(m["lods"][lvl]["measured_max"] for m in m0),
                     "measured_max_m": max(m["lods"][lvl]["measured_max"] * m["bounding_radius"] for m in m0),
                     "measured_mean_max": max(m["lods"][lvl]["measured_mean"] for m in m0),
                     "error_radius_max": max(m["lods"][lvl]["error_radius"] for m in m0),
                     "permissive": any(m["lods"][lvl]["permissive"] for m in m0),
                     "meshopt_error_max": max(m["lods"][lvl]["meshopt_error"] for m in m0)})
    return {
        "meshes": len(m0), "max_mesh_radius_m": max(m["bounding_radius"] for m in m0), "vertices": sum(m["vertices"] for m in m0), "triangles": tri,
        "acmr_file": wavg("file_order", "acmr"), "acmr_loader": wavg("loader_order", "acmr"),
        "atvr_file": wavg("file_order", "atvr"), "atvr_loader": wavg("loader_order", "atvr"),
        "overdraw_file": wavg("file_order", "overdraw"), "overdraw_loader": wavg("loader_order", "overdraw"),
        "overfetch_file": wavg("file_order", "overfetch"), "overfetch_loader": wavg("loader_order", "overfetch"),
        "lods": lods, "lod_ms": r["lod_ms"],
        "meshlets": sum(m["meshlets"]["meshlets"] for m in m0),
        "cone_reject": wavg("meshlets", "cone_reject_rate"),
        "meshlets_opt": sum(m["meshlets_optimized"]["meshlets"] for m in m0),
        "cone_reject_opt": wavg("meshlets_optimized", "cone_reject_rate"),
        "raw_bytes": r["raw_bytes"], "lossless_ratio": r["lossless_ratio"], "quantized_ratio": r["quantized_ratio"],
        "decode_lossless_gbps": r["decode_lossless_gbps"], "decode_quantized_gbps": r["decode_quantized_gbps"],
        "gltf_load_ms": r["gltf_load_ms"], "scene_decode_ms": r["scene_decode_ms"],
        "cache_file_load_ms": r["cache_file_load_ms"],
    }


def lod_scene(stem, folder):
    """Writes a scene with LOD0/1/2 of <stem> side by side (1.25 m apart) under out/<folder>."""
    d = os.path.join(OUT, folder)
    ents = [
        {"id": "Cam", "components": {"Transform": {"position": [0.0, 1.0, 4.8], "rotation_euler_deg": [-4.0, 0.0, 0.0]},
                                      "Camera": {"fov_deg": 45.0, "near_plane": 0.05, "far_plane": 100.0, "primary": True}}},
        {"id": "CamClose", "components": {"Transform": {"position": [0.0, 1.45, 2.1], "rotation_euler_deg": [-3.0, 0.0, 0.0]},
                                           "Camera": {"fov_deg": 45.0, "near_plane": 0.05, "far_plane": 100.0, "primary": False}}},
        {"id": "Sun", "components": {"Transform": {"position": [0, 10, 0], "rotation_euler_deg": [-40.0, 30.0, 0.0]},
                                      "DirectionalLight": {"color": [1.0, 0.97, 0.92], "intensity_lux": 60000.0, "cast_shadows": True}}},
        {"id": "Fill", "components": {"Transform": {"position": [0.0, 2.0, 3.0]},
                                       "PointLight": {"color": [0.85, 0.9, 1.0], "intensity_lumens": 1500.0, "radius": 10.0}}},
    ]
    for lvl, x in enumerate((-1.25, 0.0, 1.25)):
        ents.append({"id": f"Lod{lvl}", "components": {
            "Transform": {"position": [x, 0.0, 0.0]},
            "MeshRenderer": {"mesh": f"{stem}_lod{lvl}.glb", "cast_shadows": True, "visible": True}}})
    scene = {"$schema": "../../../../../schemas/yun.scene.schema.json", "version": "1.0",
             "settings": {"fixed_dt": 0.016666667, "seed": 42, "gravity": [0.0, -9.81, 0.0]}, "entities": ents}
    path = os.path.join(d, f"{folder}.yun.scene.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(scene, f, indent=1)
    return os.path.relpath(path, REPO).replace("\\", "/")


def label_strip(png, labels, out):
    im = Image.open(png).convert("RGB")
    dr = ImageDraw.Draw(im)
    w = im.width
    for i, text in enumerate(labels):
        x = int(w * (i + 0.5) / len(labels)) - 150
        dr.rectangle([x - 6, 14, x + 300, 46], fill=(0, 0, 0))
        dr.text((x, 20), text, fill=(255, 255, 255))
    im.save(out, quality=92)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=EXE)
    a = ap.parse_args()
    shots = os.path.join(E1, "shots")
    results = os.path.join(E1, "results")
    os.makedirs(shots, exist_ok=True)
    os.makedirs(results, exist_ok=True)

    steps = []
    for stem, src in MESHES.items():
        args = {"source_path": rel(src), "runs": 7, "cache_path": rel(f"{E1_REL}/out/cache/{stem}.yrscene")}
        if stem in LOD_SHOTS:
            args["lod_glb_dir"] = rel(f"{E1_REL}/out/lod_{stem}")
        steps.append({"tool": "mesh.optimize", "args": args})
    for stem, src in MESHES.items():  # error-capped LODs (1% of each mesh's bounding radius)
        args = {"source_path": rel(src), "runs": 1, "max_error": CAP}
        if stem in LOD_SHOTS:
            args["lod_glb_dir"] = rel(f"{E1_REL}/out/lod_{stem}_capped")
        steps.append({"tool": "mesh.optimize", "args": args})
    steps.append({"tool": "noise.generate", "args": {"type": "opensimplex2", "fractal": "fbm", "octaves": 3,
                                                     "width": 512, "height": 512, "threads": 1, "runs": 7}})
    steps.append({"tool": "noise.generate", "args": {"type": "opensimplex2", "fractal": "fbm", "octaves": 3,
                                                     "width": 2048, "height": 2048, "threads": 16, "runs": 5}})
    steps.append({"tool": "noise.generate", "args": {"type": "opensimplex2", "fractal": "fbm", "octaves": 3,
                                                     "width": 2048, "height": 2048, "threads": 1, "runs": 3}})
    for key, cfg in NOISE.items():
        steps.append({"tool": "noise.generate", "args": {**cfg, "width": 512, "height": 512,
                                                         "png_path": rel(f"{E1_REL}/shots/e1_noise_{key}.png")}})
    res = run_steps("e1_measure", steps, exe=a.exe)
    shutil.copy(os.path.join(OUT, "e1_measure.results.json"), os.path.join(results, "e1_measure.results.json"))
    n = len(MESHES)
    noise = res[2 * n:]
    summary = {"mesh": {stem: summarize_mesh(r) for stem, r in zip(MESHES, res[:n])},
               "mesh_capped": {stem: summarize_mesh(r) for stem, r in zip(MESHES, res[n:2 * n])},
               "max_error_cap": CAP,
               "noise": {"fbm3_512_1t_ms": noise[0]["ms"], "fbm3_2048_mt_ms": noise[1]["ms"],
                         "fbm3_2048_1t_ms": noise[2]["ms"],
                         "configs": {k: noise[3 + i] for i, k in enumerate(NOISE)}},
               "validation_errors": {"e1_measure": validation_errors("e1_measure")}}

    for stem in LOD_SHOTS:
        for mode, key, folder in (("ratio", "mesh", f"lod_{stem}"), ("capped", "mesh_capped", f"lod_{stem}_capped")):
            scene = lod_scene(stem, folder)
            cams = ("Cam", "CamClose")
            cap = [{"tool": "render.capture_aov", "args": {"width": 1920, "height": 1080, "aovs": ["lit", "normal"],
                                                           "frames": 24, "camera_entity": cam,
                                                           "output_dir": f"{E1_REL}/out/cap_{folder}/{cam}"}} for cam in cams]
            run_steps(f"cap_{folder}", cap, scene=scene, exe=a.exe)
            summary["validation_errors"][f"cap_{folder}"] = validation_errors(f"cap_{folder}")
            lods = summary[key][stem]["lods"]
            labels = [f"LOD{i} {l['triangles']} tris ({l['ratio'] * 100:.1f}%) err {l['measured_max_m'] * 1000:.1f} mm"
                      for i, l in enumerate(lods)]
            for cam in cams:
                for aov in ("lit", "normal"):
                    src = os.path.join(OUT, f"cap_{folder}", cam, f"{aov}.png")
                    tag = "" if cam == "Cam" else "_close"
                    suffix = "" if mode == "ratio" else "_capped"
                    label_strip(src, labels, os.path.join(shots, f"e1_lod_{stem}{suffix}{tag}_{aov}.jpg"))

    # Noise sheet: the six CPU maps (CPU == Slang within 1e-4, see tests/unit/anim_vfx/test_noise_field.cpp).
    sheet = Image.new("RGB", (3 * 512, 2 * 512 + 2 * 28), (0, 0, 0))
    dr = ImageDraw.Draw(sheet)
    for i, key in enumerate(NOISE):
        x, y = (i % 3) * 512, (i // 3) * (512 + 28)
        sheet.paste(Image.open(os.path.join(shots, f"e1_noise_{key}.png")).convert("RGB"), (x, y + 28))
        st = summary["noise"]["configs"][key]
        dr.text((x + 6, y + 8), f"{key}  {st['ms']:.1f} ms  hash {st['hash']}", fill=(255, 255, 255))
    sheet.save(os.path.join(shots, "e1_noise_sheet.jpg"), quality=92)

    with open(os.path.join(results, "e1_summary.json"), "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=1)
    os.makedirs(SHOT_COPY, exist_ok=True)
    for p in os.listdir(shots):
        shutil.copy(os.path.join(shots, p), os.path.join(SHOT_COPY, p))
    print(json.dumps(summary["validation_errors"]))


if __name__ == "__main__":
    main()
