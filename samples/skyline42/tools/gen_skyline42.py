"""Item 202 (Phase D1-a) scenes of the original slice `Skyline 42`: the rooftop of an apartment
tower at dusk, where residents gathered behind an incident cordon while two maintenance androids
(the conditioned MPFB2 CC0 base, samples/skyline42/characters) keep working.

  skyline42_d1a.yun.scene.json   showcase: android A loops over a 10 degree and a 20 degree ramp
                                 (foot IK, warping), android B walks to the roof door, stops
                                 (distance matching) and reaches the keypad (time warping), and a
                                 24-resident VAT crowd idles behind the cordon.
  skyline42_pose.yun.scene.json  extreme QA poses (overhead twist / deep squat / cross twist), twist
                                 joints (deform) vs plain LBS (rigid) side by side.
  bench/skyline42_bench_n{1,8,32}.yun.scene.json, bench/skyline42_vat{0,200}.yun.scene.json
                                 cost benches (flat roof, fixed camera).

Physics entities are unscaled roots with a scaled procedural cube child (Jolt ignores scale).
Run: python samples/skyline42/tools/gen_skyline42.py
"""
import json
import math
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
CHAR = "characters/skyline_android.character.json"


class Scene:
    def __init__(self):
        self.entities = []

    def ent(self, eid, components, parent=None, tags=None):
        e = {"id": eid, "components": components}
        if parent:
            e["parent"] = parent
        if tags:
            e["tags"] = tags
        self.entities.append(e)
        return eid

    def box(self, eid, center, half, material, rotation=(0, 0, 0), cast_shadows=True):
        self.ent(eid, {
            "Transform": {"position": list(center), "rotation_euler_deg": list(rotation)},
            "RigidBody": {"motion_type": "static", "mass": 0.0},
            "Collider": {"shape": "box", "half_extents": list(half), "friction": 0.8},
        }, tags=["greybox", "static"])
        self.ent(f"{eid}Mesh", {
            "Transform": {"position": [0, 0, 0], "scale": [2 * half[0], 2 * half[1], 2 * half[2]]},
            "MeshRenderer": {"mesh": "procedural://cube", "material": material, "cast_shadows": cast_shadows,
                             "visible": True},
        }, parent=eid)

    def deco(self, eid, center, scale, material, rotation=(0, 0, 0), cast_shadows=True):
        self.ent(eid, {
            "Transform": {"position": list(center), "rotation_euler_deg": list(rotation), "scale": list(scale)},
            "MeshRenderer": {"mesh": "procedural://cube", "material": material, "cast_shadows": cast_shadows,
                             "visible": True},
        })

    def write(self, rel, seed=202):
        doc = {
            "$schema": "../" * (rel.count("/") + 2) + "schemas/yun.scene.schema.json",
            "version": "1.0",
            "settings": {"fixed_dt": 0.016666668, "seed": seed, "gravity": [0.0, -9.81, 0.0]},
            "entities": self.entities,
        }
        out = ROOT / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")


def sky(s, dusk=True):
    s.ent("Systems", {"PostProcessVolume": {"bloom_enabled": True, "bloom_intensity": 0.12, "taa_enabled": True,
                                            "exposure_ev": 0.4 if dusk else 0.0, "gtao_radius": 0.8,
                                            "gtao_intensity": 1.0}})
    s.ent("Sun", {"Transform": {"position": [0, 20, 0], "rotation_euler_deg": [-18.0 if dusk else -45.0, 128.0, 0]},
                  "DirectionalLight": {"color": [1.0, 0.72, 0.5] if dusk else [1.0, 0.96, 0.9],
                                       "intensity_lux": 32000.0 if dusk else 90000.0, "cast_shadows": True}})


def rooftop(s, half_x=11.0, half_z=9.0):
    s.box("RoofSlab", (0, -0.2, 0), (half_x, 0.2, half_z), "materials/roof_concrete.yun.mat.json", cast_shadows=False)
    for eid, c, h in (("ParapetN", (0, 0.5, -half_z - 0.15), (half_x, 0.5, 0.15)),
                      ("ParapetS", (0, 0.5, half_z + 0.15), (half_x, 0.5, 0.15)),
                      ("ParapetW", (-half_x - 0.15, 0.5, 0), (0.15, 0.5, half_z))):
        s.box(eid, c, h, "materials/parapet.yun.mat.json")


def android(s, eid, pos, yaw, path, loop=True, extra=None, color=(0.62, 0.64, 0.68, 1.0)):
    comps = {
        "Transform": {"position": list(pos), "rotation_euler_deg": [0, yaw, 0]},
        "SkinnedCharacter": {"character": CHAR, "path": [list(p) for p in path], "loop": loop, "speed_mps": 1.2,
                             "base_color": list(color), "roughness": 0.36, "metallic": 0.6},
    }
    if extra:
        comps["SkinnedCharacter"].update(extra)
    s.ent(eid, comps, tags=["character"])


def ramp(s, eid, x, z_low, rise, slope_deg, width=1.6):
    """Ramp rising toward -Z from (x, 0, z_low)."""
    run = rise / math.tan(math.radians(slope_deg))
    length = math.hypot(run, rise)
    cz = z_low - run / 2
    cy = rise / 2 - 0.1 * math.cos(math.radians(slope_deg))
    s.box(eid, (x, cy, cz), (width / 2, 0.1, length / 2), "materials/ramp_steel.yun.mat.json",
          rotation=(slope_deg, 0, 0))
    return z_low - run


def showcase():
    s = Scene()
    sky(s)
    rooftop(s)
    rise = 1.0
    z_top10 = ramp(s, "Ramp10", -4.0, 2.0, rise, 10.0)
    z_top20 = ramp(s, "Ramp20", 4.0, z_top10 + rise / math.tan(math.radians(20.0)), rise, 20.0)
    plat_z0, plat_z1 = z_top10 - 2.6, z_top10
    s.box("Deck", (0, rise - 0.1, (plat_z0 + plat_z1) / 2), (5.6, 0.1, (plat_z1 - plat_z0) / 2),
          "materials/ramp_steel.yun.mat.json")
    s.box("DeckBase", (0, (rise - 0.2) / 2, (plat_z0 + plat_z1) / 2), (5.4, (rise - 0.2) / 2, (plat_z1 - plat_z0) / 2 - 0.1),
          "materials/parapet.yun.mat.json", cast_shadows=False)
    # Roof door block (east) with the keypad android B reaches for.
    s.box("StairHouse", (10.0, 1.6, 0.0), (1.0, 1.6, 2.4), "materials/parapet.yun.mat.json")
    s.deco("RoofDoor", (8.98, 1.05, 0.0), (0.06, 2.1, 1.0), "materials/door_panel.yun.mat.json")
    s.deco("Keypad", (8.95, 1.3, 0.85), (0.05, 0.18, 0.12), "materials/keypad_glow.yun.mat.json", cast_shadows=False)
    # Incident cordon (south) and the residents behind it.
    for i, x in enumerate((-7.5, -2.5, 2.5, 7.5)):
        s.deco(f"CordonPost{i}", (x, 0.5, 4.6), (0.08, 1.0, 0.08), "materials/parapet.yun.mat.json")
    s.deco("CordonTape", (0, 0.92, 4.6), (15.0, 0.06, 0.01), "materials/cordon_tape.yun.mat.json", cast_shadows=False)
    s.ent("Residents", {"Transform": {"position": [0, 0, 6.9]},
                        "VatCrowd": {"character": CHAR, "clip": "idle", "count": 24, "extent": [9.0, 1.6],
                                     "min_spacing_m": 0.95, "seed": 42, "base_color": [0.48, 0.5, 0.56, 1.0],
                                     "roughness": 0.5, "metallic": 0.3}}, tags=["crowd"])
    deck_z = (plat_z0 + plat_z1) / 2
    android(s, "AndroidA", (-4.0, 0.0, 3.6), 180.0,
            [(-4.0, 0, 2.6), (-4.0, rise, z_top10 - 0.6), (0.0, rise, deck_z), (4.0, rise, z_top10 - 0.6),
             (4.0, 0, z_top20 + 1.4), (0.0, 0, 3.2), (-4.0, 0, 3.6)])
    android(s, "AndroidB", (6.0, 0.0, 3.4), 140.0, [(7.2, 0, 2.0), (8.45, 0, 0.85)], loop=False,
            extra={"reach_at_end": True, "reach_contact_s": 1.2, "base_color": [0.72, 0.66, 0.52, 1.0]},
            color=(0.72, 0.66, 0.52, 1.0))
    for eid, pos, color, lm in (("LampW", (-9.5, 3.0, -3.0), (1.0, 0.8, 0.6), 9000.0),
                                ("LampE", (8.6, 2.6, 0.8), (0.6, 0.85, 1.0), 2500.0)):
        s.ent(eid, {"Transform": {"position": list(pos)},
                    "PointLight": {"color": list(color), "intensity_lumens": lm, "radius": 12.0}})
    s.ent("Camera", {"Transform": {"position": [0.0, 4.2, 13.5], "rotation_euler_deg": [-14.0, 0, 0]},
                     "Camera": {"fov_deg": 55.0, "near_plane": 0.05, "far_plane": 300.0, "primary": True}})
    for eid, pos, rot in (("ViewRamp", (-0.8, 1.3, 1.6), (-17.0, 72.0, 0)),
                          ("ViewDoor", (6.2, 1.7, 2.6), (-8.0, -57.0, 0)),
                          ("ViewCrowd", (0.0, 2.4, 1.0), (-10.0, 180.0, 0))):
        s.ent(eid, {"Transform": {"position": list(pos), "rotation_euler_deg": list(rot)},
                    "Camera": {"fov_deg": 55.0, "primary": False}})
    s.write("skyline42_d1a.yun.scene.json")


def pose_scene():
    """Three extreme QA poses, twist joints (front row) vs plain LBS (back row)."""
    s = Scene()
    sky(s, dusk=False)
    rooftop(s, 6.0, 5.0)
    for i, clip in enumerate(("qa_overhead_twist", "qa_deep_squat", "qa_cross_twist")):
        x = (i - 1) * 1.6
        for row, (twist, z) in enumerate((("deform", 0.8), ("rigid", -0.8))):
            android(s, f"Pose{i}{twist.capitalize()}", (x, 0.0, z), 0.0, [], extra={
                "pose_clip": clip, "pose_time_s": 0.8, "twist": twist, "foot_ik": False,
                "base_color": [0.62, 0.64, 0.68, 1.0] if row == 0 else [0.7, 0.5, 0.42, 1.0]})
    s.ent("Camera", {"Transform": {"position": [0.0, 1.5, 5.2], "rotation_euler_deg": [-6.0, 0, 0]},
                     "Camera": {"fov_deg": 50.0, "near_plane": 0.05, "far_plane": 100.0, "primary": True}})
    # Close-ups of the front (deform) row: overhead + wrist twist, and the crossed-arm torso twist.
    s.ent("ViewArms", {"Transform": {"position": [-1.6, 1.85, 2.2], "rotation_euler_deg": [2.0, 0, 0]},
                       "Camera": {"fov_deg": 38.0, "near_plane": 0.05, "far_plane": 100.0, "primary": False}})
    s.ent("ViewCross", {"Transform": {"position": [1.6, 1.4, 2.1], "rotation_euler_deg": [-4.0, 0, 0]},
                        "Camera": {"fov_deg": 38.0, "near_plane": 0.05, "far_plane": 100.0, "primary": False}})
    s.write("skyline42_pose.yun.scene.json")


def bench(n, vat=0):
    s = Scene()
    sky(s, dusk=False)
    rooftop(s, 16.0, 16.0)
    cols = max(1, math.ceil(math.sqrt(n)))
    for i in range(n):
        x = (i % cols - (cols - 1) / 2) * 2.2
        z = (i // cols) * 2.2 - 6.0
        android(s, f"Bench{i:02d}", (x, 0.0, z), 0.0, [(x, 0, z), (x, 0, z - 1.8), (x + 0.9, 0, z - 0.9)])
    if vat:
        s.ent("Crowd", {"Transform": {"position": [0, 0, -6.0]},
                        "VatCrowd": {"character": "../" + CHAR, "clip": "walk", "count": vat, "extent": [12.0, 8.0],
                                     "min_spacing_m": 0.85, "seed": 7}})
    for e in s.entities:
        sc = e["components"].get("SkinnedCharacter")
        if sc:
            sc["character"] = "../" + CHAR
    s.ent("Camera", {"Transform": {"position": [0.0, 6.0, 12.0], "rotation_euler_deg": [-22.0, 0, 0]},
                     "Camera": {"fov_deg": 60.0, "near_plane": 0.05, "far_plane": 300.0, "primary": True}})
    s.write(f"bench/skyline42_{'vat%d' % vat if vat or n == 0 else 'bench_n%d' % n}.yun.scene.json")


MATS = {
    "roof_concrete": {"metallic": 0.0, "roughness": 0.85, "base_color": [0.42, 0.41, 0.4, 1.0]},
    "parapet": {"metallic": 0.0, "roughness": 0.7, "base_color": [0.55, 0.53, 0.5, 1.0]},
    "ramp_steel": {"metallic": 0.75, "roughness": 0.5, "base_color": [0.3, 0.32, 0.35, 1.0]},
    "door_panel": {"metallic": 0.6, "roughness": 0.4, "base_color": [0.18, 0.24, 0.3, 1.0]},
    "keypad_glow": {"metallic": 0.0, "roughness": 0.3, "base_color": [0.1, 0.4, 0.5, 1.0],
                    "emissive": [0.2, 2.4, 3.0]},
    "cordon_tape": {"metallic": 0.0, "roughness": 0.6, "base_color": [0.95, 0.75, 0.1, 1.0]},
}


def materials():
    d = ROOT / "materials"
    d.mkdir(exist_ok=True)
    for name, m in MATS.items():
        doc = {"$schema": "../../../schemas/yun.mat.schema.json", "version": "1.0", "shader": "pbr_forward",
               "alpha_mode": "opaque", "double_sided": False,
               "scalars": {"metallic": m["metallic"], "roughness": m["roughness"]},
               "vectors": {"base_color": m["base_color"]}}
        if "emissive" in m:
            doc["vectors"]["emissive"] = m["emissive"]
        (d / f"{name}.yun.mat.json").write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    materials()
    showcase()
    pose_scene()
    for n in (1, 8, 32):
        bench(n)
    bench(0, vat=200)
    bench(0, vat=0)
