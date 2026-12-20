"""Item 194 (Phase C1) greybox generator: an original underwater-base core route
(entry corridor -> bulkhead door -> valve room -> terminal room) built from boxes.

Physics entities are unscaled roots (Collider half extents are absolute, as Jolt primitives ignore
Transform.scale) with a scaled `procedural://cube` child for the look, so the acoustics (which scale
box colliders) and the physics see the same size. Run: python samples/upsilon/tools/gen_upsilon.py
"""
import json
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
entities = []


def ent(eid, components, parent=None, tags=None):
    e = {"id": eid, "components": components}
    if parent:
        e["parent"] = parent
    if tags:
        e["tags"] = tags
    entities.append(e)
    return eid


def mesh_child(parent, half, material, cast_shadows=True, offset=(0, 0, 0), suffix="Mesh"):
    ent(f"{parent}{suffix}", {
        "Transform": {"position": list(offset), "scale": [2 * half[0], 2 * half[1], 2 * half[2]]},
        "MeshRenderer": {"mesh": "procedural://cube", "material": material, "cast_shadows": cast_shadows,
                         "visible": True},
    }, parent=parent)


def static_box(eid, center, half, material, absorption=0.08, transmission=-40.0, cast_shadows=True):
    ent(eid, {
        "Transform": {"position": list(center)},
        "RigidBody": {"motion_type": "static", "mass": 0.0},
        "Collider": {"shape": "box", "half_extents": list(half), "friction": 0.8,
                     "acoustic_absorption": absorption, "acoustic_transmission_db": transmission},
    }, tags=["greybox", "static"])
    mesh_child(eid, half, material, cast_shadows)


def dynamic_box(eid, center, half, material, mass, interactable=None, extra=None, rotation=(0, 0, 0)):
    comps = {
        "Transform": {"position": list(center), "rotation_euler_deg": list(rotation)},
        "RigidBody": {"motion_type": "dynamic", "mass": mass, "linear_damping": 0.1, "angular_damping": 0.2},
        "Collider": {"shape": "box", "half_extents": list(half), "friction": 0.6, "restitution": 0.1},
    }
    if interactable:
        comps["Interactable"] = interactable
    if extra:
        comps.update(extra)
    ent(eid, comps, tags=["interactive"])
    mesh_child(eid, half, material)


def room(prefix, x0, x1, z0, z1, h, floor_mat, wall_mat, skip=()):
    cx, cz, hx, hz = (x0 + x1) / 2, (z0 + z1) / 2, (x1 - x0) / 2, (z1 - z0) / 2
    static_box(f"{prefix}Floor", (cx, -0.1, cz), (hx, 0.1, hz), floor_mat, absorption=0.05, cast_shadows=False)
    static_box(f"{prefix}Ceiling", (cx, h + 0.1, cz), (hx, 0.1, hz), wall_mat, cast_shadows=False)
    if "left" not in skip:
        static_box(f"{prefix}WallL", (x0 - 0.1, h / 2, cz), (0.1, h / 2, hz), wall_mat)
    if "right" not in skip:
        static_box(f"{prefix}WallR", (x1 + 0.1, h / 2, cz), (0.1, h / 2, hz), wall_mat)


def wall_with_opening(prefix, z, x0, x1, ox0, ox1, oy1, h, mat, thick=0.15):
    """Wall across x0..x1 at z with an opening ox0..ox1 from the floor to oy1."""
    if ox0 > x0:
        static_box(f"{prefix}L", ((x0 + ox0) / 2, h / 2, z), ((ox0 - x0) / 2, h / 2, thick), mat)
    if x1 > ox1:
        static_box(f"{prefix}R", ((ox1 + x1) / 2, h / 2, z), ((x1 - ox1) / 2, h / 2, thick), mat)
    static_box(f"{prefix}Top", ((ox0 + ox1) / 2, (oy1 + h) / 2, z), ((ox1 - ox0) / 2, (h - oy1) / 2, thick), mat)


M = "materials/"
H = 3.0

# --- Systems: lighting look, impact audio, acoustics ---------------------------------------------
ent("Systems", {
    "PostProcessVolume": {"bloom_enabled": True, "bloom_intensity": 0.18, "taa_enabled": True, "exposure_ev": 1.2,
                          "volumetric_fog_enabled": True, "fog_density": 0.02, "gtao_radius": 0.8,
                          "gtao_intensity": 1.0},
    "ImpactAudio": {"enabled": True, "clip": "proc:impact", "min_impulse": 0.6, "full_impulse": 30.0,
                    "volume": 0.9, "max_per_second": 24},
})

# --- A: entry corridor (z 4 .. -10) ------------------------------------------------------------------
room("Corridor", -1.5, 1.5, -10.0, 4.0, H, M + "floor_grate.yun.mat.json", M + "hull_panel.yun.mat.json")
static_box("CorridorEnd", (0, H / 2, 4.1), (1.5, H / 2, 0.1), M + "hull_panel.yun.mat.json")
for i, z in enumerate((2.0, -3.0, -8.0)):  # ribs: read the corridor depth
    static_box(f"CorridorRib{i}L", (-1.42, H / 2, z), (0.08, H / 2, 0.12), M + "rib_dark.yun.mat.json")
    static_box(f"CorridorRib{i}R", (1.42, H / 2, z), (0.08, H / 2, 0.12), M + "rib_dark.yun.mat.json")

# --- Bulkhead with a hinged door (z = -10) ---------------------------------------------------------
wall_with_opening("Bulkhead", -10.0, -3.0, 3.0, -0.68, 0.68, 2.15, H, M + "bulkhead.yun.mat.json")
dynamic_box("BulkheadDoor", (0.0, 1.06, -10.0), (0.58, 1.04, 0.05), M + "door_hazard.yun.mat.json", 60.0,
            interactable={"kind": "door", "pivot": [-0.6, 0.0, 0.0], "axis": [0.0, 1.0, 0.0], "limit_min": 0.0,
                          "limit_max": 1.75, "friction": 20.0, "closed_transmission_db": -35.0})

# --- B: valve room (z -10 .. -18) -------------------------------------------------------------------
room("ValveRoom", -3.0, 3.0, -18.0, -10.0, H, M + "floor_grate.yun.mat.json", M + "hull_panel.yun.mat.json")
static_box("ValvePipe", (-2.9, 1.3, -14.0), (0.1, 0.09, 2.6), M + "rib_dark.yun.mat.json")
dynamic_box("ValveWheel", (-2.72, 1.3, -13.0), (0.04, 0.3, 0.3), M + "valve_red.yun.mat.json", 8.0,
            interactable={"kind": "valve", "pivot": [0.0, 0.0, 0.0], "axis": [1.0, 0.0, 0.0], "friction": 4.0,
                          "target_turns": 2.0})
mesh_child("ValveWheel", (0.05, 0.36, 0.05), M + "rib_dark.yun.mat.json", suffix="Spoke")
static_box("Cabinet", (2.7, 0.5, -15.0), (0.3, 0.5, 0.5), M + "rib_dark.yun.mat.json")
dynamic_box("CabinetDrawer", (2.19, 0.7, -15.0), (0.2, 0.14, 0.42), M + "hull_panel.yun.mat.json", 5.0,
            interactable={"kind": "drawer", "axis": [-1.0, 0.0, 0.0], "limit_min": 0.0, "limit_max": 0.38,
                          "friction": 3.0})
dynamic_box("Crate", (1.6, 0.25, -12.0), (0.25, 0.25, 0.25), M + "crate.yun.mat.json", 6.0,
            interactable={"kind": "prop"})
dynamic_box("Canister", (1.2, 0.15, -11.4), (0.1, 0.15, 0.1), M + "valve_red.yun.mat.json", 1.5,
            interactable={"kind": "prop"})
dynamic_box("CorridorCrate", (-0.9, 0.2, -5.0), (0.2, 0.2, 0.2), M + "crate.yun.mat.json", 4.0,
            interactable={"kind": "prop"})

# --- C: terminal room (z -18 .. -24), open doorway -------------------------------------------------
wall_with_opening("TerminalWall", -18.0, -3.0, 3.0, -0.8, 0.8, 2.2, H, M + "bulkhead.yun.mat.json")
room("TerminalRoom", -2.5, 2.5, -24.0, -18.0, H, M + "floor_grate.yun.mat.json", M + "hull_panel.yun.mat.json")
static_box("TerminalBack", (0, H / 2, -24.1), (2.5, H / 2, 0.1), M + "hull_panel.yun.mat.json")
static_box("Terminal", (0.0, 0.6, -23.5), (0.6, 0.6, 0.3), M + "rib_dark.yun.mat.json")
ent("TerminalScreen", {
    "Transform": {"position": [0.0, 1.45, -23.62], "rotation_euler_deg": [-15.0, 0.0, 0.0], "scale": [1.0, 0.6, 0.04]},
    "MeshRenderer": {"mesh": "procedural://cube", "material": M + "screen_glow.yun.mat.json", "visible": True},
})
ent("TerminalSocket", {"Transform": {"position": [0.42, 0.95, -23.16]}})
ent("TerminalSocketRing", {
    "Transform": {"position": [0.42, 0.95, -23.19], "scale": [0.16, 0.16, 0.02]},
    "MeshRenderer": {"mesh": "procedural://cube", "material": M + "valve_red.yun.mat.json", "visible": True},
})
static_box("Shelf", (-1.5, 0.35, -21.0), (0.3, 0.35, 0.3), M + "rib_dark.yun.mat.json")
dynamic_box("CablePlug", (-1.5, 0.75, -21.0), (0.04, 0.04, 0.08), M + "door_hazard.yun.mat.json", 0.4,
            interactable={"kind": "cable_plug", "socket": "TerminalSocket", "snap_radius_m": 0.1,
                          "cable_length_m": 3.2, "cable_anchor": [-2.4, 0.2, -22.5]})

# --- Lights --------------------------------------------------------------------------------------
for eid, pos, color, lm in (("LightCorridorA", (0, 2.7, 1.0), (0.75, 0.85, 1.0), 2500.0),
                            ("LightCorridorB", (0, 2.7, -6.5), (0.75, 0.85, 1.0), 2500.0),
                            ("LightValve", (0, 2.7, -14.0), (1.0, 0.72, 0.45), 4000.0),
                            ("LightTerminal", (0, 2.7, -21.0), (0.55, 0.8, 1.0), 3000.0)):
    ent(eid, {"Transform": {"position": list(pos)},
              "PointLight": {"color": list(color), "intensity_lumens": lm, "radius": 9.0}})

# --- Player (first person) and sightline viewpoints -----------------------------------------------
ent("Player", {
    "Transform": {"position": [0.0, 1.6, 2.8]},
    "Camera": {"fov_deg": 70.0, "near_plane": 0.05, "far_plane": 200.0, "primary": True},
    "CharacterController": {"radius": 0.3, "height": 1.75, "max_slope_deg": 40.0, "step_height": 0.3,
                            "eye_height": 1.6},
    "Interactor": {"enabled": True, "reach_m": 2.5, "grab_mode": "spring"},
    "AudioListener": {"active": True, "acoustics": True},
    "ScriptComponent": {"module_path": "scripts/fp_interact.ts", "props_json": "{}", "enabled": True},
})
for eid, pos, rot in (("ViewEntry", (0.0, 1.6, 2.8), (0, 0, 0)),
                      ("ViewDoorApproach", (0.0, 1.6, -8.4), (0, 0, 0)),
                      ("ViewValveRoom", (0.6, 1.6, -11.0), (-4.0, 20.0, 0)),
                      ("ViewTerminalRoom", (0.0, 1.6, -18.9), (-8.0, 0.0, 0))):
    ent(eid, {"Transform": {"position": list(pos), "rotation_euler_deg": list(rot)},
              "Camera": {"fov_deg": 70.0, "primary": False}})

scene = {
    "$schema": "../../schemas/yun.scene.schema.json",
    "version": "1.0",
    "settings": {"fixed_dt": 0.016666668, "seed": 194, "gravity": [0.0, -9.81, 0.0]},
    "entities": entities,
}
out = ROOT / "upsilon_core.yun.scene.json"
out.write_text(json.dumps(scene, indent=1) + "\n", encoding="utf-8")

MATS = {
    "hull_panel": {"metallic": 0.55, "roughness": 0.55, "base_color": [0.34, 0.38, 0.42, 1.0]},
    "floor_grate": {"metallic": 0.7, "roughness": 0.65, "base_color": [0.16, 0.17, 0.18, 1.0]},
    "rib_dark": {"metallic": 0.6, "roughness": 0.45, "base_color": [0.1, 0.11, 0.12, 1.0]},
    "bulkhead": {"metallic": 0.6, "roughness": 0.5, "base_color": [0.24, 0.28, 0.3, 1.0]},
    "door_hazard": {"metallic": 0.4, "roughness": 0.5, "base_color": [0.85, 0.62, 0.08, 1.0]},
    "valve_red": {"metallic": 0.5, "roughness": 0.4, "base_color": [0.7, 0.1, 0.07, 1.0]},
    "crate": {"metallic": 0.1, "roughness": 0.8, "base_color": [0.4, 0.36, 0.28, 1.0]},
    "screen_glow": {"metallic": 0.0, "roughness": 0.2, "base_color": [0.05, 0.3, 0.35, 1.0],
                    "emissive": [0.3, 0.9, 1.0, 1.0], "emissive_strength": 4.0},
}
(ROOT / "materials").mkdir(exist_ok=True)
for name, m in MATS.items():
    scalars = {"metallic": m["metallic"], "roughness": m["roughness"]}
    vectors = {"base_color": m["base_color"]}
    if "emissive" in m:
        scalars["emissive_strength"] = m["emissive_strength"]
        vectors["emissive"] = m["emissive"]
    doc = {"$schema": "../../../schemas/yun.mat.schema.json", "version": "1.0", "shader": "pbr_forward",
           "alpha_mode": "opaque", "double_sided": False, "scalars": scalars, "vectors": vectors}
    (ROOT / "materials" / f"{name}.yun.mat.json").write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")
print(f"wrote {out} ({len(entities)} entities)")
