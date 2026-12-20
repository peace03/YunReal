"""Item 205 (Phase D1-c) scenes of the original slice `Skyline 42`: unit 4207 on the 42nd floor,
the evening after the incident. A living room and a study are split by a glass partition; the pane
breaks along a trajectory from the study desk, a maintenance android (the conditioned MPFB2 CC0
base) stands in the study, and the evidence lies around.

  skyline42_d1c.yun.scene.json    showcase: forensic scan (wave from the camera, evidence /
                                  hazard / person outlines), analysis overlay (trajectory through
                                  the pane, evidence labels), reconstruction hologram of the
                                  android at its recorded spot, timeline recording, breakable
                                  glass pane (64-piece pre-fracture) and a knocked-over chair.
  skyline42_d1c_off.yun.scene.json the same room with every forensic component off (bit identity
                                  against the room without forensic components).
  skyline42_d1c_base.yun.scene.json the same room without any forensic component.

Physics entities are unscaled roots with a scaled procedural cube child (Jolt ignores scale), as
gen_skyline42.py. Run: python samples/skyline42/tools/gen_skyline42_d1c.py
"""
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from gen_skyline42 import CHAR, ROOT, Scene, android  # noqa: E402

W, D, H = 5.0, 3.6, 2.8  # half width (x), half depth (z), ceiling height
PART_X = 1.0             # partition plane (study on +x)
PANE_C = (PART_X, 1.2, 0.2)
PANE_HALF = (0.8, 1.0, 0.006)  # local: x along the partition (z world), z = thickness

MATS = {
    "d1c_floor": {"metallic": 0.0, "roughness": 0.55, "base_color": [0.36, 0.27, 0.2, 1.0]},
    "d1c_wall": {"metallic": 0.0, "roughness": 0.8, "base_color": [0.72, 0.7, 0.66, 1.0]},
    "d1c_ceiling": {"metallic": 0.0, "roughness": 0.9, "base_color": [0.8, 0.8, 0.78, 1.0]},
    "d1c_fabric": {"metallic": 0.0, "roughness": 0.85, "base_color": [0.2, 0.25, 0.32, 1.0]},
    "d1c_wood": {"metallic": 0.0, "roughness": 0.5, "base_color": [0.42, 0.28, 0.17, 1.0]},
    "d1c_metal": {"metallic": 0.85, "roughness": 0.35, "base_color": [0.6, 0.6, 0.62, 1.0]},
    "d1c_brass": {"metallic": 1.0, "roughness": 0.3, "base_color": [0.85, 0.62, 0.3, 1.0]},
    "d1c_phone": {"metallic": 0.2, "roughness": 0.25, "base_color": [0.05, 0.05, 0.06, 1.0],
                  "emissive": [0.15, 0.3, 0.45]},
    "d1c_panel_glow": {"metallic": 0.0, "roughness": 0.6, "base_color": [0.9, 0.9, 0.85, 1.0],
                       "emissive": [5.0, 4.6, 4.0]},
    "d1c_glass": {"metallic": 0.0, "roughness": 0.04, "base_color": [0.82, 0.9, 0.94, 0.22], "blend": True},
}


def materials():
    d = ROOT / "materials"
    d.mkdir(exist_ok=True)
    for name, m in MATS.items():
        doc = {"$schema": "../../../schemas/yun.mat.schema.json", "version": "1.0", "shader": "pbr_forward",
               "alpha_mode": "blend" if m.get("blend") else "opaque", "double_sided": bool(m.get("blend")),
               "scalars": {"metallic": m["metallic"], "roughness": m["roughness"]},
               "vectors": {"base_color": m["base_color"]}}
        if m.get("blend"):
            doc["scalars"]["transparent"] = 1
        if "emissive" in m:
            doc["vectors"]["emissive"] = m["emissive"]
        (d / f"{name}.yun.mat.json").write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")


def mat(name):
    return f"materials/{name}.yun.mat.json"


def room(s, prefix=""):
    """Unit 4207: floor, ceiling, walls with a window band, the partition with a door gap."""
    s.box("Floor", (0, -0.1, 0), (W, 0.1, D), mat("d1c_floor"), cast_shadows=False)
    s.deco("Ceiling", (0, H + 0.05, 0), (2 * W, 0.1, 2 * D), mat("d1c_ceiling"))
    s.box("WallW", (-W - 0.1, H / 2, 0), (0.1, H / 2, D), mat("d1c_wall"))
    s.box("WallE", (W + 0.1, H / 2, 0), (0.1, H / 2, D), mat("d1c_wall"))
    s.box("WallS", (0, H / 2, D + 0.1), (W, H / 2, 0.1), mat("d1c_wall"))
    # North: window band 0.9 .. 2.3 m (dusk outside), wall below / above.
    s.box("WallNLow", (0, 0.45, -D - 0.1), (W, 0.45, 0.1), mat("d1c_wall"))
    s.deco("WallNHigh", (0, 2.55, -D - 0.1), (2 * W, 0.5, 0.2), mat("d1c_wall"))
    for i, x in enumerate((-3.4, -0.2, 3.0)):
        s.deco(f"Mullion{i}", (x, 1.6, -D - 0.1), (0.12, 1.4, 0.16), mat("d1c_metal"))
    # Partition along z at x = PART_X: solid wall south of the pane, door gap north of it.
    pz0, pz1 = PANE_C[2] - PANE_HALF[0], PANE_C[2] + PANE_HALF[0]
    s.box("PartitionS", (PART_X, H / 2, (pz1 + D) / 2), (0.06, H / 2, (D - pz1) / 2), mat("d1c_wall"))
    s.box("PartitionLow", (PART_X, 0.1, PANE_C[2]), (0.06, 0.1, PANE_HALF[0]), mat("d1c_metal"))
    s.box("PartitionHigh", (PART_X, (2.2 + H) / 2, PANE_C[2]), (0.06, (H - 2.2) / 2, PANE_HALF[0]), mat("d1c_wall"))
    door0 = -D + 1.3
    s.box("PartitionN", (PART_X, H / 2, (door0 - D) / 2), (0.06, H / 2, (door0 + D) / 2), mat("d1c_wall"))
    s.box("PartitionDoorTop", (PART_X, (2.1 + H) / 2, (door0 + pz0) / 2), (0.06, (H - 2.1) / 2, (pz0 - door0) / 2),
          mat("d1c_wall"))
    # Ceiling light panels and a warm lamp in each room.
    for i, (x, z) in enumerate(((-2.6, 1.2), (3.0, -0.8))):
        s.deco(f"CeilPanel{i}", (x, H - 0.01, z), (1.2, 0.02, 0.6), mat("d1c_panel_glow"), cast_shadows=False)
        s.ent(f"CeilLight{i}", {"Transform": {"position": [x, H - 0.3, z]},
                                "PointLight": {"color": [1.0, 0.93, 0.82], "intensity_lumens": 1500.0,
                                               "radius": 9.0}})
    s.ent("LampStudy", {"Transform": {"position": [3.9, 1.5, -2.6]},
                        "PointLight": {"color": [1.0, 0.7, 0.45], "intensity_lumens": 900.0, "radius": 6.0}})


def furniture(s):
    # Living room: sofa, coffee table, shelf; study: desk, shelf, the chair knocked over.
    s.box("SofaBase", (-3.6, 0.22, 2.4), (1.1, 0.22, 0.45), mat("d1c_fabric"))
    s.deco("SofaBack", (-3.6, 0.6, 2.82), (2.2, 0.55, 0.16), mat("d1c_fabric"))
    s.box("CoffeeTable", (-2.2, 0.21, 0.9), (0.55, 0.21, 0.35), mat("d1c_wood"))
    s.box("ShelfLiving", (-4.75, 1.0, -1.0), (0.2, 1.0, 0.8), mat("d1c_wood"))
    s.box("Desk", (3.6, 0.38, -2.2), (0.8, 0.38, 0.4), mat("d1c_wood"))
    s.box("ShelfStudy", (4.75, 1.1, 1.4), (0.2, 1.1, 0.9), mat("d1c_wood"))
    # The chair fell during the incident: a dynamic body on its side (timeline track).
    s.ent("Chair", {"Transform": {"position": [2.6, 0.24, -1.2], "rotation_euler_deg": [0, 25, 82]},
                    "RigidBody": {"motion_type": "dynamic", "mass": 6.0},
                    "Collider": {"shape": "box", "half_extents": [0.22, 0.24, 0.22], "friction": 0.7}})
    s.ent("ChairMesh", {"Transform": {"scale": [0.44, 0.48, 0.44]},
                        "MeshRenderer": {"mesh": "procedural://cube", "material": mat("d1c_metal"),
                                         "visible": True}}, parent="Chair")


def evidence(s, forensic=True, off=False):
    items = [
        ("E01Casing", (2.1, 0.012, -0.6), (0.012, 0.03, 0.012), "procedural://cylinder", "d1c_brass", (0, 0, 90),
         "evidence", "E-01 CASING", "9 mm, 0.4 m from desk"),
        ("E02Phone", (-1.9, 0.43, 0.8), (0.075, 0.009, 0.15), "procedural://cube", "d1c_phone", (0, 20, 0),
         "evidence", "E-02 PHONE", "last call 21:47"),
        ("E03Impact", (-4.86, 1.45, 0.62), (0.03, 0.06, 0.06), "procedural://uv_sphere", "d1c_metal", (0, 0, 0),
         "evidence", "E-03 IMPACT", "wall, h 1.45 m"),
    ]
    for eid, pos, scale, mesh, m, rot, cat, text, detail in items:
        comps = {"Transform": {"position": list(pos), "rotation_euler_deg": list(rot), "scale": list(scale)},
                 "MeshRenderer": {"mesh": mesh, "material": mat(m), "visible": True}}
        if forensic:
            comps["ForensicScannable"] = {"enabled": not off, "label": text, "category": cat}
            comps["ForensicOverlay"] = {"enabled": not off, "text": text, "detail": detail,
                                        "anchor_offset": [0, 0.02, 0],
                                        "color": [1.0, 0.78, 0.3, 1.0]}
        s.ent(eid, comps, tags=["evidence"])


def forensic_set(s, off=False):
    on = not off
    s.ent("Scanner", {"Transform": {}, "ForensicScan": {"active": on, "wave_speed_mps": 6.0, "range_m": 14.0,
                                                        "outline_px": 2.0}})
    s.ent("Timeline", {"ForensicTimeline": {"enabled": on, "record_hz": 30.0, "duration_s": 20.0}})
    # Trajectory: study desk -> through the pane -> living room wall (E-03).
    s.ent("Trajectory", {"Transform": {},
                         "ForensicOverlay": {"enabled": on, "text": "T-1 TRAJECTORY", "detail": "desk -> pane -> E-03",
                                             "anchor_offset": [3.2, 1.28, -1.9],
                                             "trajectory": [[3.3, 1.25, -1.95], [PART_X, 1.35, PANE_C[2]],
                                                            [-4.86, 1.45, 0.62]],
                                             "color": [1.0, 0.35, 0.25, 1.0], "line_width_px": 2.5}})
    # Reconstruction hologram: where the android stood when the pane broke.
    s.ent("Reconstruction", {"Transform": {"position": [-0.4, 0.0, 0.5], "rotation_euler_deg": [0, 70, 0]},
                             "ForensicHologram": {"enabled": on, "mesh": "characters/skyline_android.glb",
                                                  "color": [0.3, 0.85, 1.0], "intensity": 1.4}})


def pane(s, forensic=True, off=False):
    comps = {"Transform": {"position": list(PANE_C), "rotation_euler_deg": [0, 90, 0],
                           "scale": [2 * PANE_HALF[0], 2 * PANE_HALF[1], 2 * PANE_HALF[2]]},
             "MeshRenderer": {"mesh": "procedural://cube", "material": mat("d1c_glass"), "visible": True,
                              "cast_shadows": False}}
    if forensic:
        comps["Destructible"] = {"enabled": not off, "kind": "glass", "half_extents": list(PANE_HALF),
                                 "pieces": 64, "seed": 42, "impact_point": [-0.05, 0.15, 0.0],
                                 "impact_bias": 0.65, "impulse": 1.2, "material": mat("d1c_glass")}
        comps["ForensicScannable"] = {"enabled": not off, "label": "H-1 GLASS", "category": "hazard"}
    s.ent("GlassPane", comps, tags=["glass"])


def person(s, forensic=True, off=False):
    android(s, "Android", (2.4, 0.0, 0.9), -120.0, [], extra={"foot_ik": False})
    if forensic:
        s.entities[-1]["components"]["ForensicScannable"] = {"enabled": not off, "label": "P-1", "category": "person"}


def cameras(s):
    s.ent("Camera", {"Transform": {"position": [-4.3, 1.75, 3.1], "rotation_euler_deg": [-11.0, -58.0, 0]},
                     "Camera": {"fov_deg": 62.0, "near_plane": 0.05, "far_plane": 120.0, "primary": True}})
    for eid, pos, rot in (("ViewPane", (-1.6, 1.4, 1.9), (-4.0, -70.0, 0)),
                          ("ViewStudy", (0.2, 1.6, -2.7), (-14.0, -118.0, 0)),
                          ("ViewTop", (-1.0, 2.6, 2.6), (-38.0, -35.0, 0))):
        s.ent(eid, {"Transform": {"position": list(pos), "rotation_euler_deg": list(rot)},
                    "Camera": {"fov_deg": 62.0, "near_plane": 0.05, "far_plane": 120.0, "primary": False}})


def systems(s):
    s.ent("Systems", {"PostProcessVolume": {"bloom_enabled": True, "bloom_intensity": 0.1, "taa_enabled": True,
                                            "exposure_ev": -0.6, "gtao_radius": 0.8, "gtao_intensity": 1.0}})
    s.ent("Sun", {"Transform": {"position": [0, 20, 0], "rotation_euler_deg": [-9.0, 200.0, 0]},
                  "DirectionalLight": {"color": [1.0, 0.62, 0.42], "intensity_lux": 9000.0, "cast_shadows": True}})


def build(kind):
    s = Scene()
    systems(s)
    room(s)
    furniture(s)
    forensic = kind != "base"
    off = kind == "off"
    evidence(s, forensic, off)
    pane(s, forensic, off)
    person(s, forensic, off)
    if forensic:
        forensic_set(s, off)
    cameras(s)
    return s


if __name__ == "__main__":
    materials()
    build("show").write("skyline42_d1c.yun.scene.json", seed=205)
    build("off").write("skyline42_d1c_off.yun.scene.json", seed=205)
    build("base").write("skyline42_d1c_base.yun.scene.json", seed=205)
    print("ok")
