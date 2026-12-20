"""Item 208 (Phase D1-d) vertical slice of the original `Skyline 42`: unit 4207, 21:50.

Laid-off facilities engineer Teo Varga holds his neighbour Mira Han at the terrace railing.
Negotiation android SN-4 enters at the foyer, investigates (foyer -> living room / kitchen ->
study -> broken glass partition) and negotiates on the terrace. Everything here (people, names,
lines, layout, colours) is original; the clue / deduction graph is
samples/skyline42/narrative/skyline42_hostage.yun.narrative.json.

  skyline42_d1d.yun.scene.json       D1-d on: NarrativeDirector + NarrativeClue on every clue (its
                                     evidence label appears when the clue is found),
                                     CameraDirector on the camera (follows SN-4, partner Varga),
                                     CameraShot (terrace standoff), GreyboxTelemetry; with the D1-a
                                     characters, D1-b soft tissue (SN-4 face) and D1-c forensics.
  skyline42_d1d_off.yun.scene.json   the same with every D1-d component disabled (bit identity).
  skyline42_d1d_base.yun.scene.json  the same without D1-d components ("before": fixed cameras).

Physics entities are unscaled roots with a scaled procedural cube child (Jolt ignores scale).
Run: python samples/skyline42/tools/gen_skyline42_d1d.py
"""
import json
import math
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from gen_skyline42 import ROOT, Scene, android  # noqa: E402
from gen_skyline42_d1c import materials as d1c_materials, mat  # noqa: E402

W, D, H = 5.0, 3.6, 2.8      # unit 4207 main block: x [-5, 5], z [-3.6, 3.6]
PART_X = 1.0                 # glass partition (study on +x)
PANE_C = (PART_X, 1.2, 0.2)
PANE_HALF = (0.8, 1.0, 0.006)
FOYER_X0 = -8.2              # foyer: x [-8.2, -5], z [0.8, 3.6]
TERRACE_Z0 = -7.2            # terrace: x [1, 5], z [-7.2, -3.6]
DOOR_X = (3.0, 4.2)          # terrace door gap in the north wall
GRAPH = "narrative/skyline42_hostage.yun.narrative.json"

MATS = {
    "d1d_concrete": {"metallic": 0.0, "roughness": 0.85, "base_color": [0.46, 0.46, 0.47, 1.0]},
    "d1d_rail": {"metallic": 0.9, "roughness": 0.3, "base_color": [0.55, 0.57, 0.6, 1.0]},
    "d1d_paper": {"metallic": 0.0, "roughness": 0.9, "base_color": [0.88, 0.87, 0.82, 1.0]},
    "d1d_blood": {"metallic": 0.0, "roughness": 0.3, "base_color": [0.32, 0.02, 0.03, 1.0]},
    "d1d_access": {"metallic": 0.3, "roughness": 0.4, "base_color": [0.05, 0.08, 0.1, 1.0],
                   "emissive": [0.2, 0.9, 0.6]},
    "d1d_insulin": {"metallic": 0.1, "roughness": 0.35, "base_color": [0.85, 0.85, 0.9, 1.0],
                    "emissive": [0.05, 0.12, 0.3]},
    "d1d_counter": {"metallic": 0.1, "roughness": 0.45, "base_color": [0.18, 0.2, 0.22, 1.0]},
    "d1d_photo": {"metallic": 0.0, "roughness": 0.5, "base_color": [0.7, 0.55, 0.35, 1.0]},
    "d1d_city": {"metallic": 0.2, "roughness": 0.7, "base_color": [0.08, 0.09, 0.12, 1.0],
                 "emissive": [0.6, 0.45, 0.25]},
}


def materials():
    d1c_materials()
    d = ROOT / "materials"
    for name, m in MATS.items():
        doc = {"$schema": "../../../schemas/yun.mat.schema.json", "version": "1.0", "shader": "pbr_forward",
               "alpha_mode": "opaque", "double_sided": False,
               "scalars": {"metallic": m["metallic"], "roughness": m["roughness"]},
               "vectors": {"base_color": m["base_color"]}}
        if "emissive" in m:
            doc["vectors"]["emissive"] = m["emissive"]
        (d / f"{name}.yun.mat.json").write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")


def unit(s):
    """Foyer, living room + kitchen, study, partition with a door gap, terrace."""
    s.box("Floor", (-1.6, -0.1, 0.0), (6.6, 0.1, D), mat("d1c_floor"), cast_shadows=False)
    s.deco("Ceiling", (-1.6, H + 0.05, 0.0), (13.2, 0.1, 7.2), mat("d1c_ceiling"))
    # Foyer walls and the entry door frame (west).
    s.box("FoyerWallN", ((FOYER_X0 - W) / 2, H / 2, 0.7), ((-W - FOYER_X0) / 2, H / 2, 0.1), mat("d1c_wall"))
    s.box("FoyerWallS", ((FOYER_X0 - W) / 2, H / 2, D + 0.1), (1.6, H / 2, 0.1), mat("d1c_wall"))
    s.box("FoyerWallW", (FOYER_X0 - 0.1, H / 2, 2.2), (0.1, H / 2, 1.5), mat("d1c_wall"))
    # Living room west wall with the door from the foyer (z 1.4 .. 2.6).
    s.box("WallWN", (-W - 0.1, H / 2, -1.1), (0.1, H / 2, 2.5), mat("d1c_wall"))
    s.box("WallWS", (-W - 0.1, H / 2, 3.1), (0.1, H / 2, 0.5), mat("d1c_wall"))
    s.box("WallWTop", (-W - 0.1, (2.1 + H) / 2, 2.0), (0.1, (H - 2.1) / 2, 0.6), mat("d1c_wall"))
    s.box("WallE", (W + 0.1, H / 2, 0), (0.1, H / 2, D), mat("d1c_wall"))
    s.box("WallS", (0, H / 2, D + 0.1), (W, H / 2, 0.1), mat("d1c_wall"))
    # North wall: window band (0.9 .. 2.3 m) and the terrace door (x 3.0 .. 4.2).
    s.box("WallNLow", ((-W + DOOR_X[0]) / 2, 0.45, -D - 0.1), ((DOOR_X[0] + W) / 2, 0.45, 0.1), mat("d1c_wall"))
    s.box("WallNEast", ((DOOR_X[1] + W) / 2, H / 2, -D - 0.1), ((W - DOOR_X[1]) / 2, H / 2, 0.1), mat("d1c_wall"))
    s.deco("WallNHigh", (0, 2.55, -D - 0.1), (2 * W, 0.5, 0.2), mat("d1c_wall"))
    for i, x in enumerate((-3.4, -0.2, 2.2)):
        s.deco(f"Mullion{i}", (x, 1.6, -D - 0.1), (0.12, 1.4, 0.16), mat("d1c_metal"))
    # Partition at x = PART_X: wall south of the pane, door gap north of it (z -3.6 .. -2.3).
    pz0, pz1 = PANE_C[2] - PANE_HALF[0], PANE_C[2] + PANE_HALF[0]
    s.box("PartitionS", (PART_X, H / 2, (pz1 + D) / 2), (0.06, H / 2, (D - pz1) / 2), mat("d1c_wall"))
    s.box("PartitionLow", (PART_X, 0.1, PANE_C[2]), (0.06, 0.1, PANE_HALF[0]), mat("d1c_metal"))
    s.box("PartitionHigh", (PART_X, (2.2 + H) / 2, PANE_C[2]), (0.06, (H - 2.2) / 2, PANE_HALF[0]), mat("d1c_wall"))
    door0 = -D + 1.3
    s.box("PartitionN", (PART_X, H / 2, (door0 - D) / 2), (0.06, H / 2, (door0 + D) / 2), mat("d1c_wall"))
    s.box("PartitionDoorTop", (PART_X, (2.1 + H) / 2, (door0 + pz0) / 2), (0.06, (H - 2.1) / 2, (pz0 - door0) / 2),
          mat("d1c_wall"))
    # Terrace: slab, railing, side walls; the next tower (overwatch) and the skyline beyond.
    tz = (TERRACE_Z0 - D) / 2
    s.box("TerraceSlab", (3.0, -0.1, tz), (2.0, 0.1, (D - TERRACE_Z0) / 2 - D), mat("d1d_concrete"),
          cast_shadows=False)
    s.box("Railing", (3.0, 0.52, TERRACE_Z0 - 0.04), (2.0, 0.52, 0.04), mat("d1d_rail"))
    s.box("TerraceWallW", (PART_X - 0.1, 0.6, tz), (0.1, 0.6, (D - TERRACE_Z0) / 2 - D), mat("d1d_concrete"))
    s.box("TerraceWallE", (W + 0.1, 0.6, tz), (0.1, 0.6, (D - TERRACE_Z0) / 2 - D), mat("d1d_concrete"))
    for i, (x, z, w, top) in enumerate(((-30, -60, 8, 20), (6, -70, 10, 40), (40, -55, 9, 10), (-6, -95, 12, 60))):
        s.deco(f"Tower{i}", (x, (top - 150) / 2, z), (w, top + 150, w), mat("d1d_city"), cast_shadows=False)
    # Lights: ceiling panels, the study lamp, the terrace flood light.
    for i, (x, z) in enumerate(((-2.6, 1.2), (3.0, -0.8), (-6.6, 2.2))):
        s.deco(f"CeilPanel{i}", (x, H - 0.01, z), (1.2, 0.02, 0.6), mat("d1c_panel_glow"), cast_shadows=False)
        s.ent(f"CeilLight{i}", {"Transform": {"position": [x, H - 0.3, z]},
                                "PointLight": {"color": [1.0, 0.93, 0.82], "intensity_lumens": 1400.0,
                                               "radius": 9.0}})
    s.ent("LampStudy", {"Transform": {"position": [3.9, 1.5, -2.6]},
                        "PointLight": {"color": [1.0, 0.7, 0.45], "intensity_lumens": 900.0, "radius": 6.0}})
    s.ent("TerraceFlood", {"Transform": {"position": [4.6, 2.6, -4.0]},
                           "PointLight": {"color": [0.75, 0.85, 1.0], "intensity_lumens": 2600.0, "radius": 10.0}})


def furniture(s):
    s.box("SofaBase", (-3.6, 0.22, 2.4), (1.1, 0.22, 0.45), mat("d1c_fabric"))
    s.deco("SofaBack", (-3.6, 0.6, 2.82), (2.2, 0.55, 0.16), mat("d1c_fabric"))
    s.box("CoffeeTable", (-2.2, 0.21, 0.9), (0.55, 0.21, 0.35), mat("d1c_wood"))
    s.box("Counter", (-3.9, 0.45, -3.2), (1.0, 0.45, 0.3), mat("d1d_counter"))
    s.box("Fridge", (-4.6, 0.95, -2.3), (0.35, 0.95, 0.35), mat("d1c_metal"))
    s.box("Bin", (-2.45, 0.2, -3.25), (0.15, 0.2, 0.15), mat("d1c_metal"))
    s.box("Desk", (3.6, 0.38, -2.2), (0.8, 0.38, 0.4), mat("d1c_wood"))
    s.box("ShelfStudy", (4.75, 1.1, 1.4), (0.2, 1.1, 0.9), mat("d1c_wood"))
    s.box("Planter", (1.6, 0.3, -6.6), (0.35, 0.3, 0.35), mat("d1d_concrete"))
    s.ent("Chair", {"Transform": {"position": [2.6, 0.24, -1.2], "rotation_euler_deg": [0, 25, 82]},
                    "RigidBody": {"motion_type": "dynamic", "mass": 6.0},
                    "Collider": {"shape": "box", "half_extents": [0.22, 0.24, 0.22], "friction": 0.7}})
    s.ent("ChairMesh", {"Transform": {"scale": [0.44, 0.48, 0.44]},
                        "MeshRenderer": {"mesh": "procedural://cube", "material": mat("d1c_metal"), "visible": True}},
          parent="Chair")


# id, node, position, scale, mesh, material, rotation, overlay text, overlay detail
CLUES = [
    ("EDoorLog", "c_door_log", (FOYER_X0 + 0.02, 1.35, 1.25), (0.03, 0.2, 0.14), "procedural://cube", "d1d_access",
     (0, 0, 0), "D-01 ACCESS LOG", "FAC-118 T.VARGA 21:12"),
    ("EPhone", "c_phone", (-1.9, 0.43, 0.8), (0.075, 0.009, 0.15), "procedural://cube", "d1c_phone", (0, 20, 0),
     "E-02 PHONE", "last call 21:47, 38 s"),
    ("EBlood", "c_blood", (0.35, 0.004, -1.55), (0.07, 0.004, 0.05), "procedural://cylinder", "d1d_blood", (0, 0, 0),
     "E-04 BLOOD", "drops -> terrace"),
    ("ENotice", "c_notice", (-2.9, 0.05, -3.0), (0.14, 0.06, 0.11), "procedural://uv_sphere", "d1d_paper",
     (0, 30, 0), "E-05 LETTER", "position eliminated"),
    ("EInsulin", "c_insulin", (-4.2, 0.92, -3.15), (0.015, 0.07, 0.015), "procedural://cylinder", "d1d_insulin",
     (0, 0, 90), "E-06 INSULIN PEN", "empty, 3.1 mmol/L"),
    ("ECasing", "c_casing", (2.1, 0.012, -0.6), (0.012, 0.03, 0.012), "procedural://cylinder", "d1c_brass",
     (0, 0, 90), "E-01 CASING", "9 mm, one shot"),
    ("EPhoto", "c_photo", (4.53, 1.5, 1.2), (0.02, 0.18, 0.24), "procedural://cube", "d1d_photo", (0, 0, 0),
     "E-07 PHOTO", "'Ana, 14'"),
]


def clues(s, d1d=True, off=False):
    for eid, node, pos, scale, mesh, m, rot, text, detail in CLUES:
        comps = {"Transform": {"position": list(pos), "rotation_euler_deg": list(rot), "scale": list(scale)},
                 "MeshRenderer": {"mesh": mesh, "material": mat(m), "visible": True},
                 "ForensicScannable": {"enabled": True, "label": text, "category": "evidence"},
                 "ForensicOverlay": {"enabled": False, "text": text, "detail": detail, "anchor_offset": [0, 0.03, 0],
                                     "color": [1.0, 0.78, 0.3, 1.0]}}
        if d1d:
            comps["NarrativeClue"] = {"enabled": not off, "node": node}
        s.ent(eid, comps, tags=["evidence"])
    for i, (x, z) in enumerate(((0.7, -1.6), (1.5, -1.75), (2.5, -2.6), (3.5, -3.4))):
        s.deco(f"BloodDrop{i}", (x, 0.004, z), (0.045, 0.004, 0.035), mat("d1d_blood"), cast_shadows=False)


def pane(s, d1d=True, off=False):
    comps = {"Transform": {"position": list(PANE_C), "rotation_euler_deg": [0, 90, 0],
                           "scale": [2 * PANE_HALF[0], 2 * PANE_HALF[1], 2 * PANE_HALF[2]]},
             "MeshRenderer": {"mesh": "procedural://cube", "material": mat("d1c_glass"), "visible": True,
                              "cast_shadows": False},
             "Destructible": {"enabled": True, "kind": "glass", "half_extents": list(PANE_HALF), "pieces": 64,
                              "seed": 42, "impact_point": [-0.05, 0.15, 0.0], "impact_bias": 0.65, "impulse": 1.2,
                              "material": mat("d1c_glass")},
             "ForensicScannable": {"enabled": True, "label": "H-1 GLASS", "category": "hazard"}}
    if d1d:
        comps["NarrativeClue"] = {"enabled": not off, "node": "c_glass"}
    s.ent("GlassPane", comps, tags=["glass"])


def people(s, d1d=True, off=False):
    # Same conditioned MPFB2 CC0 base for every person (D1-a), told apart by palette.
    # SN-4 just came in and faces the entry door panel (the first clue).
    android(s, "SN4", (-6.6, 0.0, 1.8), -90.0, [], extra={"soft_tissue": "face", "foot_ik": True},
            color=(0.8, 0.82, 0.86, 1.0))
    s.entities[-1]["components"]["SkinnedCharacter"]["emissive"] = [0.0, 0.08, 0.12]
    android(s, "Varga", (2.7, 0.0, -6.5), 0.0, [], color=(0.27, 0.3, 0.22, 1.0))
    android(s, "Mira", (3.4, 0.0, -6.7), -15.0, [], color=(0.52, 0.2, 0.26, 1.0))
    android(s, "Officer", (-7.7, 0.0, 3.1), 70.0, [], color=(0.1, 0.12, 0.2, 1.0))
    ids = [e["id"] for e in s.entities]
    for eid in ("Varga", "Mira", "Officer"):
        s.entities[ids.index(eid)]["components"]["SkinnedCharacter"]["roughness"] = 0.7
    if d1d:  # terrace anchor for time-per-location (dialogue: never fired by a scan)
        s.entities[ids.index("Varga")]["components"]["NarrativeClue"] = {"enabled": not off, "node": "t_greet",
                                                                         "on_scan": False}


def forensic_layer(s):
    s.ent("Scanner", {"Transform": {}, "ForensicScan": {"active": False, "wave_speed_mps": 6.0, "range_m": 4.5,
                                                        "outline_px": 2.0}})
    s.ent("Timeline", {"ForensicTimeline": {"enabled": True, "record_hz": 30.0, "duration_s": 20.0}})
    s.ent("Trajectory", {"Transform": {},
                         "ForensicOverlay": {"enabled": False, "text": "T-1 TRAJECTORY", "detail": "desk -> pane -> wall",
                                             "anchor_offset": [3.2, 1.28, -1.9],
                                             "trajectory": [[3.3, 1.25, -1.95], [PART_X, 1.35, PANE_C[2]],
                                                            [-4.86, 1.45, 0.62]],
                                             "color": [1.0, 0.35, 0.25, 1.0], "line_width_px": 2.5}})
    s.ent("Reconstruction", {"Transform": {"position": [3.3, 0.0, -1.5], "rotation_euler_deg": [0, -100, 0]},
                             "ForensicHologram": {"enabled": False, "mesh": "characters/skyline_android.glb",
                                                  "color": [0.3, 0.85, 1.0], "intensity": 1.4}})


def look(pos, at):
    """Engine euler (pitch, yaw, 0) degrees looking from pos at `at` (forward = (-sin yaw, ., -cos yaw))."""
    dx, dy, dz = at[0] - pos[0], at[1] - pos[1], at[2] - pos[2]
    yaw = math.degrees(math.atan2(-dx, -dz))
    pitch = math.degrees(math.atan2(dy, math.hypot(dx, dz)))
    return [round(pitch, 3), round(yaw, 3), 0.0]


def cameras(s, d1d=True, off=False):
    cam = {"Transform": {"position": [-4.3, 1.75, 3.1], "rotation_euler_deg": [-11.0, -58.0, 0]},
           "Camera": {"fov_deg": 62.0, "near_plane": 0.05, "far_plane": 300.0, "primary": True}}
    if d1d:
        cam["CameraDirector"] = {"enabled": not off, "target": "SN4", "partner": "Varga", "arm_length": 2.6,
                                 "probe_radius": 0.2, "blend_s": 0.6}
    s.ent("Camera", cam)
    # Fixed designer views ("before": one per segment), aimed at the segment's action.
    for eid, pos, at in (("ViewFoyer", (-5.3, 2.2, 3.4), (-8.0, 1.0, 1.2)),
                         ("ViewLiving", (-0.5, 2.0, 3.2), (-3.0, 0.9, 1.4)),
                         ("ViewKitchen", (-0.3, 2.0, 0.6), (-2.6, 0.6, -2.6)),
                         ("ViewStudy", (4.6, 2.1, 2.9), (2.2, 0.9, -0.6)),
                         ("ViewPartition", (-1.6, 1.6, 1.9), (1.0, 1.2, 0.2)),
                         ("ViewTerrace", (4.6, 2.0, -3.9), (2.9, 1.1, -6.5))):
        s.ent(eid, {"Transform": {"position": list(pos), "rotation_euler_deg": look(pos, at)},
                    "Camera": {"fov_deg": 62.0, "near_plane": 0.05, "far_plane": 300.0, "primary": False}})
    spos = (4.7, 1.8, -4.4)
    shot = {"Transform": {"position": list(spos), "rotation_euler_deg": look(spos, (3.4, 1.45, -6.7))}}
    if d1d:
        shot["CameraShot"] = {"active": False, "priority": 30, "fov_deg": 48.0, "look_at": "Mira"}
    s.ent("ShotStandoff", shot)


def systems(s, d1d=True, off=False):
    s.ent("Systems", {"PostProcessVolume": {"bloom_enabled": True, "bloom_intensity": 0.1, "taa_enabled": True,
                                            "exposure_ev": -0.6, "gtao_radius": 0.8, "gtao_intensity": 1.0}})
    s.ent("Sun", {"Transform": {"position": [0, 20, 0], "rotation_euler_deg": [-6.0, 200.0, 0]},
                  "DirectionalLight": {"color": [1.0, 0.55, 0.38], "intensity_lux": 6000.0, "cast_shadows": True}})
    if d1d:
        s.ent("Story", {"NarrativeDirector": {"enabled": not off, "graph": GRAPH}})
        s.ent("Telemetry", {"GreyboxTelemetry": {"enabled": not off, "target": "SN4", "sample_hz": 10.0,
                                                 "origin": [-8.5, -7.5], "cell_m": 0.5, "cells_x": 30,
                                                 "cells_z": 24}})


def build(kind):
    s = Scene()
    d1d = kind != "base"
    off = kind == "off"
    systems(s, d1d, off)
    unit(s)
    furniture(s)
    clues(s, d1d, off)
    pane(s, d1d, off)
    people(s, d1d, off)
    forensic_layer(s)
    cameras(s, d1d, off)
    return s


if __name__ == "__main__":
    materials()
    build("show").write("skyline42_d1d.yun.scene.json", seed=208)
    build("off").write("skyline42_d1d_off.yun.scene.json", seed=208)
    build("base").write("skyline42_d1d_base.yun.scene.json", seed=208)
    print("ok")
