# Generates the item 176 MCP step files (captures / benches) of the detail-trick experiments.
# Writes steps/*.json; the files are what the LOG reproduces. Measurement only: no scene data.
#   python -P tools/make_steps.py
import json
import os

HERE = os.path.dirname(os.path.abspath(__file__))
STEPS = os.path.join(HERE, "..", "steps")
D12 = "$REPO/docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json"
PPV = "/entities/3/components/PostProcessVolume"
REVIEW = "/entities/1/components/Transform"

# Path D views: name -> review_cam Transform (None = the player camera).
VIEWS = {
    "player": None,
    "window": {"position": [4.6, 1.95, 3.0], "rotation_euler_deg": [0, -112, 0], "scale": [1, 1, 1]},
    "rock": {"position": [22.3, 1.5, -4.6], "rotation_euler_deg": [-12, -116, 0], "scale": [1, 1, 1]},
    "falls": {"position": [9.0, 1.8, -14.0], "rotation_euler_deg": [8, 160, 0], "scale": [1, 1, 1]},
}


def ppv(**kv):
    return {"tool": "scene.patch", "args": {"patch": [{"op": "add", "path": f"{PPV}/{k}", "value": v} for k, v in kv.items()]}}


def capture(name, view, frames=96):
    steps = []
    args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": frames,
            "output_dir": f"$REPO/docs/experiments/detail_tricks_2026/out/$WHO/{name}_{view}"}
    if VIEWS[view] is not None:
        steps.append({"tool": "scene.patch", "args": {"patch": [{"op": "replace", "path": REVIEW, "value": VIEWS[view]}]}})
        args["camera_entity"] = "review_cam"
    steps.append({"tool": "render.capture_aov", "args": args})
    return steps


def write(name, steps):
    with open(os.path.join(STEPS, name + ".json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(steps, f, indent=1)


# Interior window material (material.write, the window glass entity switched to it).
INTERIOR_MAT = {"tool": "material.write", "args": {
    "material_path": "materials/window_interior_d176.yun.mat.json", "merge": False,
    "base_color_factor": [0.6, 0.6, 0.6, 1], "metallic_factor": 0, "roughness_factor": 0.05,
    "scalars": {"interior_depth": 3.0, "interior_seed": 3, "interior_light": 6.0, "interior_curtains": 0.6,
                "interior_brightness": 0.55},
    "vectors": {"interior_room_size": [3.0, 2.4], "interior_room_offset": [-1.5, -2.65],
                "interior_light_color": [1.0, 0.7, 0.42]}}}
GLASS = {"tool": "scene.patch", "args": {"patch": [{"op": "replace", "path": "/entities/51/components/MeshRenderer/material",
                                                    "value": "materials/window_interior_d176.yun.mat.json"}]}}


def interior_mat(name, light, bright=0.35, curtains=0.6, size=(1.1, 0.9), offset=(0.25, -2.45), depth=3.0):
    path = f"materials/window_interior_{name}.yun.mat.json"
    mat = {"tool": "material.write", "args": {
        "material_path": path, "merge": False,
        "base_color_factor": [0.6, 0.6, 0.6, 1], "metallic_factor": 0, "roughness_factor": 0.05,
        "scalars": {"interior_depth": depth, "interior_seed": 3, "interior_light": light, "interior_curtains": curtains,
                    "interior_brightness": bright},
        "vectors": {"interior_room_size": list(size), "interior_room_offset": list(offset),
                    "interior_light_color": [1.0, 0.7, 0.42]}}}
    glass = {"tool": "scene.patch", "args": {"patch": [{"op": "replace", "path": "/entities/51/components/MeshRenderer/material",
                                                        "value": path}]}}
    return [mat, glass]


def tune_interior():
    steps = [{"tool": "scene.load", "args": {"scene_path": D12}}]
    for name, light, bright in (("a", 0.0, 0.6), ("b", 0.0, 1.0), ("c", 0.05, 0.6), ("d", 0.12, 0.6)):
        steps += interior_mat(name, light, bright)
        steps += capture(name, "window", frames=48)
        steps += capture(name, "player", frames=48)
    write("tune_interior", steps)


def decal(kind, center, **kw):
    args = {"kind": kind, "center": center}
    args.update(kw)
    return {"tool": "scene.add_decals", "args": args}


def shaft(name, pos, scale, intensity=1.0, seed=0):
    ent = {"id": name, "components": {
        "Transform": {"position": pos, "rotation_euler_deg": [0, 0, 0], "scale": scale},
        "LightShaft": {"intensity": intensity, "align_to_sun": True, "seed": seed}}}
    return {"tool": "scene.patch", "args": {"patch": [{"op": "add", "path": "/entities/-", "value": ent}]}}


# Path D dressing of item 176: decals on the cabin wall and rocks, sun shafts through the canopy.
PATHD_DECALS = [
    decal("water_stain", [7.5, 1.35, 4.2], normal=[-1, 0, 0], size_m=1.1, depth_m=0.6, id_prefix="d176_stain", seed=3),
    decal("grime", [7.5, 0.35, 2.6], normal=[-1, 0, 0], size_m=2.4, depth_m=0.8, id_prefix="d176_grime", seed=4),
    decal("grime", [7.5, 0.35, 5.0], normal=[-1, 0, 0], size_m=2.4, depth_m=0.8, id_prefix="d176_grime", seed=5),
    decal("moss", [26.5, 0.5, -2.5], wrap_half_extents=[1.3, 0.8, 1.3], size_m=1.6, id_prefix="d176_moss", seed=6),
    decal("crack", [26.5, 0.5, -2.5], wrap_half_extents=[1.3, 0.8, 1.3], size_m=1.2, id_prefix="d176_crack", seed=7,
          opacity=0.8),
    decal("moss", [12.0, 1.5, -23.5], wrap_half_extents=[3.0, 2.5, 3.0], size_m=2.5, id_prefix="d176_fmoss", seed=8),
]
# Several thin beams with gaps read as sun through the canopy; one wide box reads as a smear.
PATHD_SHAFTS = [shaft("d176_shaft_a", [4.0, 3.2, 0.2], [0.45, 14, 0.6], 0.7, 1),
                shaft("d176_shaft_b", [5.2, 3.6, -1.4], [0.3, 14, 0.45], 0.6, 2),
                shaft("d176_shaft_c", [6.5, 3.0, -2.6], [0.55, 14, 0.7], 0.5, 3),
                shaft("d176_shaft_d", [3.2, 2.6, 1.6], [0.25, 14, 0.4], 0.6, 4)]


def tune_fx():
    steps = [{"tool": "scene.load", "args": {"scene_path": D12}}]
    steps += [s_ for s_ in PATHD_DECALS]
    steps += PATHD_SHAFTS
    for v in ("player", "window", "rock"):
        steps += capture("fx", v, frames=96)
    write("tune_fx", steps)


# MS1 terrain rock walls (stage3 coast headland, canyon ridge): rock_detail and cliff decals.
MS1 = {
    "coast": {"cam": [-112, 4.79, 30], "decal_center": [-50, 0, 25]},
    "canyon": {"cam": [-6, 1.95, -320], "decal_center": [-6, 0, -380]},
}


def ms1_capture(scene, name, frames=96):
    out = []
    for cam in (None, "review_cam"):
        args = {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": frames,
                "output_dir": f"$REPO/docs/experiments/detail_tricks_2026/out/$WHO/{scene}_{name}_{cam or 'player'}"}
        if cam:
            args["camera_entity"] = cam
        out.append({"tool": "render.capture_aov", "args": args})
    return out


def ms1_steps(scene):
    path = f"$REPO/docs/experiments/prompt_to_scene/stage3/{scene}/{scene}.yun.scene.json"
    c = MS1[scene]["decal_center"]
    steps = [{"tool": "scene.load", "args": {"scene_path": path}}]
    steps += ms1_capture(scene, "off")
    steps.append(ppv(rock_detail=1.0, surface_detail=1.0))
    steps += ms1_capture(scene, "rock")
    steps.append(decal("crack", c, count=60, radius_m=120, size_m=7, depth_m=5, min_slope_deg=38,
                       pattern_scale_m=3, id_prefix="d176_rcrack", seed=11))
    steps.append(decal("water_stain", c, count=40, radius_m=120, size_m=6, depth_m=5, min_slope_deg=45,
                       pattern_scale_m=2.5, id_prefix="d176_rstain", seed=12))
    steps += ms1_capture(scene, "decal")
    return steps


FINISH = ppv(surface_detail=1.0, rock_detail=1.0, film_grain=0.2, chromatic_aberration=0.002)
INTERIOR = interior_mat("d176", 0.05, 0.6)
D12_REL = "docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json"
BASE = {"exe": "../jellyfish-base/build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe",
        "cwd": "../jellyfish-base"}


def bench():
    v = [dict(name="base_d12", scene=D12_REL, **BASE),
         dict(name="new_d12_off", scene=D12_REL),
         dict(name="new_d12_finish", scene=D12_REL, steps=[FINISH]),
         dict(name="new_d12_all", scene=D12_REL, steps=[FINISH] + INTERIOR + PATHD_DECALS + PATHD_SHAFTS)]
    for sc in ("canyon", "coast"):
        rel = f"docs/experiments/prompt_to_scene/stage3/{sc}/{sc}.yun.scene.json"
        v.append(dict(name=f"new_{sc}_off", scene=rel))
        v.append(dict(name=f"new_{sc}_finish", scene=rel, steps=[FINISH]))
    cfg = {"frames": 300, "pass_samples": 7, "width": 1920, "height": 1080, "variants": v}
    with open(os.path.join(STEPS, "bench.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(cfg, f, indent=1)
    # Validation layer on, 60 frames: every feature (light shafts too) on path D and both MS1 scenes.
    val = {"frames": 60, "pass_samples": 1, "width": 1920, "height": 1080, "validation": True,
           "variants": [x for x in v if x["name"] in ("new_d12_all", "new_canyon_finish", "new_coast_finish")]}
    with open(os.path.join(STEPS, "validation.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(val, f, indent=1)


def ab_off():
    """Base exe vs new exe with every item 176 feature off (bit-identity check, run with $WHO=base/new)."""
    steps = [{"tool": "scene.load", "args": {"scene_path": D12}}]
    for v in ("player", "window"):
        steps += capture("ab", v, frames=64)
    canyon = "$REPO/docs/experiments/prompt_to_scene/stage3/canyon/canyon.yun.scene.json"
    steps.append({"tool": "scene.load", "args": {"scene_path": canyon}})
    steps += ms1_capture("canyon", "ab", frames=64)
    write("ab_off", steps)


def final():
    """Portfolio captures: path D off vs the adopted set (finish + interior window + decals)."""
    steps = [{"tool": "scene.load", "args": {"scene_path": D12}}]
    for v in ("player", "window", "rock"):
        steps += capture("off", v)
    steps += [FINISH] + INTERIOR + PATHD_DECALS
    for v in ("player", "window", "rock"):
        steps += capture("on", v)
    write("final_pathd", steps)


def main():
    os.makedirs(STEPS, exist_ok=True)
    # Smoke: every feature on, one view each, against the default scene.
    smoke = [{"tool": "scene.load", "args": {"scene_path": D12}}]
    for v in VIEWS:
        smoke += capture("off", v)
    smoke.append(ppv(surface_detail=1.0, rock_detail=1.0, film_grain=0.3))
    smoke += [INTERIOR_MAT, GLASS]
    for v in VIEWS:
        smoke += capture("on", v)
    write("smoke_pathd", smoke)
    tune_interior()
    tune_fx()
    bench()
    ab_off()
    final()
    write("ms1_rock", ms1_steps("coast") + ms1_steps("canyon"))


if __name__ == "__main__":
    main()
