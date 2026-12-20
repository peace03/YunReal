"""Item 195 (Phase C2) Upsilon v2: the C1 greybox route (entry corridor -> pressure door -> machine
room -> terminal room) dressed with the self-generated hard-surface kit (assets/meshes, built from
assets/recipes by tools/build_assets.py), a motorized pressure door with hydraulic pistons, steam and
status lights, an XPBD cable into the terminal socket, decorative ceiling cables, a diegetic RTT
terminal and a dark gaze-led look (light pools, leading lines, saturated status lights).

The C1 scene (upsilon_core.yun.scene.json) is left untouched. Physics stays on unscaled roots with
box colliders (Jolt primitives ignore Transform.scale); meshes are children.
Run: python samples/upsilon/tools/gen_upsilon_v2.py
"""
import json
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
entities = []
M = "materials/v2/"  # own folder: the item 194 scene keeps its materials/*.yun.mat.json
MESH = "assets/meshes/"
H = 3.0


def ent(eid, components, parent=None, tags=None):
    e = {"id": eid, "components": components}
    if parent:
        e["parent"] = parent
    if tags:
        e["tags"] = tags
    entities.append(e)
    return eid


def mesh(eid, path, pos=(0, 0, 0), rot=(0, 0, 0), scale=(1, 1, 1), material=None, parent=None, shadows=True):
    mr = {"mesh": path, "cast_shadows": shadows, "visible": True}
    if material:
        mr["material"] = material
    return ent(eid, {"Transform": {"position": list(pos), "rotation_euler_deg": list(rot), "scale": list(scale)},
                     "MeshRenderer": mr}, parent=parent)


def cube_child(parent, half, material, offset=(0, 0, 0), suffix="Mesh", shadows=True):
    mesh(f"{parent}{suffix}", "procedural://cube", offset, (0, 0, 0), (2 * half[0], 2 * half[1], 2 * half[2]),
         material, parent=parent, shadows=shadows)


def static_box(eid, center, half, material=None, absorption=0.08, transmission=-40.0, visible=True, edges=False):
    col = {"shape": "box", "half_extents": list(half), "friction": 0.8,
           "acoustic_absorption": absorption, "acoustic_transmission_db": transmission}
    if edges:
        col["enhanced_edges"] = True
    ent(eid, {"Transform": {"position": list(center)},
              "RigidBody": {"motion_type": "static", "mass": 0.0}, "Collider": col}, tags=["static"])
    if visible and material:
        cube_child(eid, half, material)


def room(prefix, x0, x1, z0, z1, floor_visible=False):
    cx, cz, hx, hz = (x0 + x1) / 2, (z0 + z1) / 2, (x1 - x0) / 2, (z1 - z0) / 2
    static_box(f"{prefix}Floor", (cx, -0.1, cz), (hx, 0.1, hz), M + "base_dark.yun.mat.json", absorption=0.05,
               visible=floor_visible, edges=True)
    static_box(f"{prefix}Ceiling", (cx, H + 0.1, cz), (hx, 0.1, hz), M + "base_dark.yun.mat.json")
    static_box(f"{prefix}WallL", (x0 - 0.1, H / 2, cz), (0.1, H / 2, hz), M + "base_dark.yun.mat.json")
    static_box(f"{prefix}WallR", (x1 + 0.1, H / 2, cz), (0.1, H / 2, hz), M + "base_dark.yun.mat.json")
    # Dressing: grating plates (3 x 2 m) and ribbed wall panels (1.2 m) on both walls.
    nz = int(round((z1 - z0) / 2.0))
    nx = max(1, int(round((x1 - x0) / 3.0)))
    for ix in range(nx):
        for iz in range(nz):
            mesh(f"{prefix}Plate{ix}_{iz}", MESH + "floor_plate.glb",
                 (x0 + (ix + 0.5) * (x1 - x0) / nx, 0.0, z1 - 1.0 - 2.0 * iz),
                 scale=((x1 - x0) / nx / 3.0, 1, 1), material=M + "floor_grate.yun.mat.json", shadows=False)
    n_panels = int((z1 - z0) / 1.2)
    for side, x, ry in (("L", x0, 90), ("R", x1, -90)):
        for i in range(n_panels):
            mesh(f"{prefix}Panel{side}{i}", MESH + "rib_panel.glb", (x, 0.0, z1 - 0.6 - 1.2 * i), (0, ry, 0),
                 material=M + "hull_panel.yun.mat.json")


def pipe(eid, a, b, radius, material, axis="z"):
    """procedural://cylinder (unit, +Y) laid between a and b along one axis."""
    cx, cy, cz = [(a[i] + b[i]) / 2 for i in range(3)]
    length = abs(b["xyz".index(axis)] - a["xyz".index(axis)])
    rot = {"x": (0, 0, 90), "y": (0, 0, 0), "z": (90, 0, 0)}[axis]
    mesh(eid, "procedural://cylinder", (cx, cy, cz), rot, (2 * radius, length, 2 * radius), M + material)


def light(eid, pos, color, lumens, radius):
    ent(eid, {"Transform": {"position": list(pos)},
              "PointLight": {"color": list(color), "intensity_lumens": lumens, "radius": radius}})


# --- Systems: dark look (light pools carry the route), impact audio, acoustics --------------------
ent("Systems", {
    "PostProcessVolume": {"bloom_enabled": True, "bloom_intensity": 0.22, "taa_enabled": True, "exposure_ev": 0.6,
                          "volumetric_fog_enabled": True, "fog_density": 0.035, "gtao_radius": 0.8,
                          "gtao_intensity": 1.2, "surface_detail": 1.0, "film_grain": 0.08},
    # Sealed interior: no sky; a faint environment term only lifts the blacks (the lamps do the rest).
    "SkyAtmosphere": {"ibl_intensity": 0.1, "sky_intensity": 0.0},
    "ImpactAudio": {"enabled": True, "clip": "proc:impact", "min_impulse": 0.6, "full_impulse": 30.0,
                    "volume": 0.9, "max_per_second": 24},
})

# --- A: entry corridor (z 4 .. -9.6) ------------------------------------------------------------
room("Corridor", -1.5, 1.5, -9.6, 4.0)
static_box("CorridorEnd", (0, H / 2, 4.1), (1.5, H / 2, 0.1), M + "base_dark.yun.mat.json")
# Leading lines: two pipe runs on the left wall and a cable tray on the ceiling converge on the door.
pipe("PipeHigh", (-1.3, 2.45, 3.9), (-1.3, 2.45, -9.3), 0.07, "pipe_steel.yun.mat.json")
pipe("PipeLow", (-1.32, 0.35, 3.9), (-1.32, 0.35, -9.3), 0.09, "pipe_steel.yun.mat.json")
for i, z in enumerate((3.0, -0.5, -4.0, -7.5)):
    mesh(f"PipeClamp{i}", "procedural://cube", (-1.38, 2.45, z), scale=(0.16, 0.2, 0.06), material=M + "base_dark.yun.mat.json")
for i in range(7):
    mesh(f"CableTray{i}", MESH + "cable_tray.glb", (0.85, 2.86, 3.0 - 2.0 * i), material=M + "base_dark.yun.mat.json")
for i, z in enumerate((2.0, -2.0, -6.0)):  # ceiling cables sagging between tray hooks
    ent(f"TrayHook{i}A", {"Transform": {"position": [0.85, 2.8, z + 1.8]}})
    ent(f"TrayHook{i}B", {"Transform": {"position": [0.85, 2.8, z - 1.6]}})
    ent(f"CeilingCable{i}", {"Transform": {"position": [0.85, 2.8, z]},
                              "Cable": {"start": f"TrayHook{i}A", "end": f"TrayHook{i}B", "length_m": 3.75,
                                        "segments": 18, "radius_m": 0.018, "material": M + "cable_rubber.yun.mat.json",
                                        "collide": False, "substeps": 4}})
for i, z in enumerate((1.6, -3.2)):  # the last corridor lamp stays clear of the door approach
    mesh(f"CorridorLamp{i}", MESH + "lamp_cage.glb", (0, 2.95, z))
    # Near-neutral cool white: the saturation view showed a strong blue cast competing with the status lamps.
    light(f"LightCorridor{i}", (0, 2.7, z), (0.8, 0.88, 1.0), 420.0, 5.0)

# --- Pressure door B-2 (bulkhead z = -10): leaves slide over the frame face ----------------------
static_box("BulkheadL", (-2.3, H / 2, -10.0), (1.65, H / 2, 0.15), M + "base_dark.yun.mat.json")
static_box("BulkheadR", (2.3, H / 2, -10.0), (1.65, H / 2, 0.15), M + "base_dark.yun.mat.json")
static_box("BulkheadTop", (0.0, (2.0 + H) / 2, -10.0), (0.65, (H - 2.0) / 2, 0.15), M + "base_dark.yun.mat.json")
mesh("DoorFrame", MESH + "pressure_door_frame.glb", (0.0, 0.0, -9.8))
for side, sx in (("A", 1.0), ("B", -1.0)):
    leaf = f"Leaf{side}"
    ent(leaf, {"Transform": {"position": [0.335 * sx, 1.03, -9.5]},  # 1 cm seam between the leaves
               "RigidBody": {"motion_type": "dynamic", "mass": 140.0, "linear_damping": 0.4, "angular_damping": 0.4,
                             "ccd": True},
               "Collider": {"shape": "box", "half_extents": [0.33, 1.0, 0.05], "friction": 0.15,
                            "acoustic_transmission_db": -45.0}}, tags=["door"])
    mesh(f"{leaf}Mesh", MESH + "pressure_door_leaf.glb", (0, 0, 0), parent=leaf)  # both faces toward the corridor
    ent(f"{leaf}Pin", {"Transform": {"position": [0.22 * sx, 0.78, 0.12]}}, parent=leaf)
    # Hydraulic actuator: cylinder on the bulkhead, rod reaching the leaf pin.
    ent(f"Piston{side}", {"Transform": {"position": [1.95 * sx, 1.81, -9.38]},
                          "HydraulicPiston": {"target": f"{leaf}Pin", "rod": f"Piston{side}Rod", "rod_offset_m": 0.65}})
    mesh(f"Piston{side}Body", MESH + "piston_cylinder.glb", scale=(1, 2.2, 1), parent=f"Piston{side}")
    mesh(f"Piston{side}Rod", MESH + "piston_rod.glb", parent=f"Piston{side}")
    mesh(f"Piston{side}Mount", "procedural://cube", (1.95 * sx, 1.81, -9.75), scale=(0.2, 0.2, 0.5),
         material=M + "base_dark.yun.mat.json")
for i, y in enumerate((0.35, 1.7)):  # locking bolts across the seam (children of leaf A, retract along +X)
    mesh(f"Bolt{i}", MESH + "door_bolt.glb", (-0.36, y - 1.03, 0.07), parent="LeafA")
# Status lamps in front of the frame's lintel bracket, doubled in size: the saturated cue must read from the entry.
mesh("StatusHousing", MESH + "status_housing.glb", (0, 2.42, -9.36), scale=(2, 2, 2))
for i, (name, mat) in enumerate((("LampLocked", "lamp_red"), ("LampBusy", "lamp_amber"), ("LampOpen", "lamp_green"))):
    mesh(name, "procedural://uv_sphere", (-0.26 + 0.26 * i, 2.42, -9.28), scale=(0.15, 0.15, 0.15),
         material=M + f"{mat}.yun.mat.json", shadows=False)
light("DoorStatusLight", (0, 2.35, -9.2), (1.0, 0.1, 0.05), 420.0, 3.5)
# The brightest pool sits on the door (short radius: the walls behind the player stay dark).
light("LightDoorPool", (0, 2.55, -9.0), (1.0, 0.76, 0.48), 2400.0, 3.6)
light("ValveAccent", (-0.75, 1.65, -8.3), (1.0, 0.82, 0.6), 140.0, 1.1)  # catches the red wheel
for side, sx in (("L", -1.0), ("R", 1.0)):
    ent(f"Steam{side}", {"Transform": {"position": [0.78 * sx, 2.05, -9.42]},
                         "ParticleEmitter": {"rate_per_sec": 180.0, "lifetime_sec": 1.3, "start_speed": 1.1,
                                             "start_size": 0.14, "start_color": [0.78, 0.84, 0.9, 0.3],
                                             "gravity": [0.0, 0.5, 0.0], "max_particles": 512, "enabled": False}})
ent("DoorB2", {"Transform": {"position": [0.0, 1.0, -9.5], "scale": [1.3, 2.0, 0.25]},  # scale = sightline bounds
               "PressureDoor": {"leaf_a": "LeafA", "leaf_b": "LeafB", "axis": [1.0, 0.0, 0.0], "travel_m": 0.7,
                                "open_speed_mps": 0.32, "motor_force_n": 9000.0, "motor_hz": 4.0,
                                "trigger": "ValveWheel", "equalize_s": 2.5, "unlock_s": 0.8,
                                "bolts": ["Bolt0", "Bolt1"], "bolt_travel_m": 0.09,
                                "steam": ["SteamL", "SteamR"], "status_lights": ["DoorStatusLight"],
                                "status_lamps": ["LampLocked", "LampBusy", "LampOpen"]}})
# Valve that releases the door: on the left wall in the light pool, before the door.
pipe("ValveFeed", (-1.48, 1.2, -8.6), (-1.22, 1.2, -8.6), 0.05, "pipe_steel.yun.mat.json", axis="x")
ent("ValveWheel", {"Transform": {"position": [-1.18, 1.2, -8.6]},
                   "RigidBody": {"motion_type": "dynamic", "mass": 8.0, "linear_damping": 0.1, "angular_damping": 0.2},
                   "Collider": {"shape": "convex", "mesh": "assets/conditioned/valve_wheel.collision.glb",
                                "friction": 0.6},
                   "MeshRenderer": {"mesh": MESH + "valve_wheel.glb", "cast_shadows": True, "visible": True},
                   "Interactable": {"kind": "valve", "pivot": [0.0, 0.0, 0.0], "axis": [1.0, 0.0, 0.0],
                                    "friction": 4.0, "target_turns": 1.25}}, tags=["interactive"])

# --- B: machine room (z -10 .. -18) ----------------------------------------------------------------
room("MachineRoom", -3.0, 3.0, -18.0, -10.15)
pipe("MachinePipeA", (-2.8, 2.5, -10.3), (-2.8, 2.5, -17.8), 0.12, "pipe_steel.yun.mat.json")
pipe("MachinePipeB", (2.75, 0.4, -10.3), (2.75, 0.4, -17.8), 0.15, "pipe_rust.yun.mat.json")
static_box("Cabinet", (2.55, 0.5, -15.0), (0.3, 0.5, 0.5), M + "base_dark.yun.mat.json")
ent("CabinetDrawer", {"Transform": {"position": [2.04, 0.7, -15.0]},
                      "RigidBody": {"motion_type": "dynamic", "mass": 5.0, "linear_damping": 0.1, "angular_damping": 0.2},
                      "Collider": {"shape": "box", "half_extents": [0.2, 0.14, 0.42], "friction": 0.6},
                      "Interactable": {"kind": "drawer", "axis": [-1.0, 0.0, 0.0], "limit_min": 0.0,
                                       "limit_max": 0.38, "friction": 3.0}}, tags=["interactive"])
cube_child("CabinetDrawer", (0.2, 0.14, 0.42), M + "hull_plain.yun.mat.json")
for eid, pos, half, mass in (("Crate", (1.6, 0.25, -12.0), (0.25, 0.25, 0.25), 6.0),
                             ("CrateB", (1.9, 0.25, -12.7), (0.25, 0.25, 0.25), 6.0),
                             ("Canister", (1.2, 0.15, -11.4), (0.1, 0.15, 0.1), 1.5)):
    ent(eid, {"Transform": {"position": list(pos)},
              "RigidBody": {"motion_type": "dynamic", "mass": mass, "linear_damping": 0.1, "angular_damping": 0.2},
              "Collider": {"shape": "box", "half_extents": list(half), "friction": 0.6, "restitution": 0.1},
              "Interactable": {"kind": "prop"}}, tags=["interactive"])
    cube_child(eid, half, M + ("crate.yun.mat.json" if "Crate" in eid else "valve_red.yun.mat.json"))
light("LightMachine", (0, 2.7, -14.0), (1.0, 0.7, 0.42), 900.0, 7.0)
mesh("MachineLamp", MESH + "lamp_cage.glb", (0, 2.95, -14.0))

# --- C: terminal room (z -18 .. -24) -------------------------------------------------------------
static_box("TerminalWallL", (-1.9, H / 2, -18.0), (1.1, H / 2, 0.15), M + "base_dark.yun.mat.json")
static_box("TerminalWallR", (1.9, H / 2, -18.0), (1.1, H / 2, 0.15), M + "base_dark.yun.mat.json")
static_box("TerminalWallTop", (0, (2.2 + H) / 2, -18.0), (0.8, (H - 2.2) / 2, 0.15), M + "base_dark.yun.mat.json")
room("TerminalRoom", -2.5, 2.5, -24.0, -18.15)
static_box("TerminalBack", (0, H / 2, -24.1), (2.5, H / 2, 0.1), M + "base_dark.yun.mat.json")
static_box("Terminal", (0.0, 0.6, -23.5), (0.6, 0.6, 0.3), visible=False)
mesh("TerminalConsole", MESH + "terminal_console.glb", (0.0, 0.0, -23.45))
ent("TerminalScreen", {
    "Transform": {"position": [0.0, 1.48, -23.56], "rotation_euler_deg": [-12.0, 0.0, 0.0], "scale": [0.9, 0.56, 0.01]},
    "MeshRenderer": {"mesh": "procedural://cube", "material": M + "terminal_screen.yun.mat.json", "visible": True,
                     "cast_shadows": False},
    "DiegeticScreen": {"name": "Terminal", "width": 512, "height": 320, "columns": 40, "rows": 13, "lines": [
        "#UPSILON  PRESSURE CONTROL  B-2",
        "=  STATUS                                ",
        "DOOR B-2      {DoorB2.state}",
        "LEAVES        {DoorB2.open}  {DoorB2.bar:14}",
        "VALVE V-7     {ValveWheel.done}  {ValveWheel.value} turns",
        "CABLE LINK    {CablePlug.done}",
        "",
        "!HULL STRESS  SECTOR 4  127%",
        "!PUMP P-3     OFFLINE",
        "",
        "> equalize -> unlock -> open",
    ], "refresh_hz": 8.0, "brightness": 1.2}})
light("LightTerminal", (0, 2.6, -21.5), (0.5, 0.75, 1.0), 700.0, 6.0)
light("ScreenSpill", (0, 1.5, -23.0), (0.35, 0.9, 0.8), 160.0, 2.2)
ent("TerminalSocket", {"Transform": {"position": [0.42, 0.95, -23.16]}})
mesh("TerminalSocketRing", MESH + "cable_socket.glb", (0.42, 0.95, -23.19))
static_box("Shelf", (-1.5, 0.35, -21.0), (0.3, 0.35, 0.3), M + "base_dark.yun.mat.json")
ent("CablePlug", {"Transform": {"position": [-1.5, 0.75, -21.0]},
                  "RigidBody": {"motion_type": "dynamic", "mass": 0.4, "linear_damping": 0.1, "angular_damping": 0.2},
                  "Collider": {"shape": "box", "half_extents": [0.04, 0.04, 0.08], "friction": 0.6},
                  "Interactable": {"kind": "cable_plug", "socket": "TerminalSocket", "snap_radius_m": 0.1,
                                   "cable_length_m": 3.2, "cable_anchor": [-2.4, 0.2, -22.5]}}, tags=["interactive"])
cube_child("CablePlug", (0.04, 0.04, 0.08), M + "lamp_amber.yun.mat.json")
ent("CableAnchor", {"Transform": {"position": [-2.4, 0.2, -22.5]}})
ent("PlugCable", {"Transform": {"position": [-2.4, 0.2, -22.5]},
                  "Cable": {"start": "CableAnchor", "end": "CablePlug", "end_offset": [0.0, 0.0, 0.07],
                            "length_m": 3.2, "segments": 28, "radius_m": 0.016,
                            "material": M + "cable_rubber.yun.mat.json", "substeps": 6}})

# --- Finish: condensation streaks, rust runs, grime ------------------------------------------------
decals = []
for i, z in enumerate((2.5, -1.5, -5.5)):
    decals.append((f"WetStreakL{i}", (-1.45, 1.6, z), (0, 0, -90), (1.4, 0.2, 1.0), "water_stain",
                   {"roughness": 0.12, "roughness_strength": 0.85, "stain_color": [0.06, 0.07, 0.07], "stain_mix": 0.3}))
for i, z in enumerate((-11.5, -15.5)):
    decals.append((f"RustRunB{i}", (2.95, 1.0, z), (0, 0, 90), (1.6, 0.2, 1.4), "water_stain",
                   {"stain_color": [0.22, 0.09, 0.035], "stain_mix": 0.85, "pattern_scale_m": 0.6}))
for i, (x, z) in enumerate(((-1.0, -9.0), (1.1, -8.8), (0.0, -16.0), (-1.8, -22.8))):
    decals.append((f"FloorGrime{i}", (x, 0.02, z), (0, 0, 0), (1.6, 0.2, 1.6), "grime",
                   {"stain_color": [0.12, 0.08, 0.05], "stain_mix": 0.4}))
for eid, pos, rot, scale, kind, extra in decals:
    d = {"kind": kind, "color": [1.0, 1.0, 1.0, 0.85], "seed": len(eid)}
    d.update(extra)
    ent(eid, {"Transform": {"position": list(pos), "rotation_euler_deg": list(rot), "scale": list(scale)}, "Decal": d})

# --- Player (first person) and viewpoints ---------------------------------------------------------
ent("Player", {
    "Transform": {"position": [0.0, 1.6, 2.8]},
    "Camera": {"fov_deg": 70.0, "near_plane": 0.05, "far_plane": 200.0, "primary": True},
    "CharacterController": {"radius": 0.3, "height": 1.75, "max_slope_deg": 40.0, "step_height": 0.3,
                            "eye_height": 1.6},
    "Interactor": {"enabled": True, "reach_m": 2.5, "grab_mode": "spring", "show_hand": True,
                   "hand_material": M + "glove.yun.mat.json"},
    "AudioListener": {"active": True, "acoustics": True},
    "ScriptComponent": {"module_path": "scripts/fp_interact.ts", "props_json": "{}", "enabled": True},
})
for eid, pos, rot in (("ViewEntry", (0.0, 1.6, 2.8), (0, 0, 0)),
                      ("ViewDoorApproach", (0.0, 1.6, -6.0), (0, 0, 0)),
                      ("ViewValve", (-0.3, 1.6, -7.3), (-12.0, 40.0, 0)),
                      ("ViewMachineRoom", (0.6, 1.6, -10.8), (-6.0, 20.0, 0)),
                      ("ViewTerminalRoom", (0.0, 1.6, -19.2), (-8.0, 0.0, 0))):
    ent(eid, {"Transform": {"position": list(pos), "rotation_euler_deg": list(rot)},
              "Camera": {"fov_deg": 70.0, "primary": False}})

scene = {"$schema": "../../schemas/yun.scene.schema.json", "version": "1.0",
         "settings": {"fixed_dt": 0.016666668, "seed": 195, "gravity": [0.0, -9.81, 0.0]},
         "entities": entities}
out = ROOT / "upsilon_v2.yun.scene.json"
out.write_text(json.dumps(scene, indent=1) + "\n", encoding="utf-8")

TEX = "textures/"
MATS = {
    "base_dark": {"metallic": 0.6, "roughness": 0.55, "base_color": [0.05, 0.055, 0.06, 1.0]},
    "hull_plain": {"metallic": 0.6, "roughness": 0.5, "base_color": [0.18, 0.2, 0.22, 1.0]},
    "hull_panel": {"metallic": 1.0, "roughness": 1.0, "base_color": [1.0, 1.0, 1.0, 1.0],
                   "textures": {"albedo": ("hull_panel_albedo.png", "srgb"), "normal": ("hull_panel_normal.png", "linear"),
                                "metallic_roughness": ("hull_panel_mr.png", "linear")}},
    "floor_grate": {"metallic": 1.0, "roughness": 1.0, "base_color": [1.0, 1.0, 1.0, 1.0],
                    "textures": {"albedo": ("floor_grate_albedo.png", "srgb"), "normal": ("floor_grate_normal.png", "linear"),
                                 "metallic_roughness": ("floor_grate_mr.png", "linear")}},
    "pipe_steel": {"metallic": 0.85, "roughness": 0.35, "base_color": [0.32, 0.34, 0.36, 1.0]},
    "pipe_rust": {"metallic": 0.3, "roughness": 0.8, "base_color": [0.2, 0.09, 0.04, 1.0]},
    "cable_rubber": {"metallic": 0.0, "roughness": 0.62, "base_color": [0.025, 0.025, 0.028, 1.0]},
    "crate": {"metallic": 0.1, "roughness": 0.8, "base_color": [0.11, 0.12, 0.085, 1.0]},
    "valve_red": {"metallic": 0.5, "roughness": 0.4, "base_color": [0.62, 0.07, 0.05, 1.0]},
    "glove": {"metallic": 0.0, "roughness": 0.75, "base_color": [0.08, 0.09, 0.1, 1.0]},
    # Saturated status colours against desaturated steel (gaze principle 3).
    "lamp_red": {"metallic": 0.0, "roughness": 0.3, "base_color": [0.3, 0.02, 0.01, 1.0],
                 "emissive": [1.0, 0.06, 0.03, 1.0], "emissive_strength": 12.0},
    "lamp_amber": {"metallic": 0.0, "roughness": 0.3, "base_color": [0.3, 0.15, 0.01, 1.0],
                   "emissive": [1.0, 0.5, 0.05, 1.0], "emissive_strength": 12.0},
    "lamp_green": {"metallic": 0.0, "roughness": 0.3, "base_color": [0.02, 0.3, 0.05, 1.0],
                   "emissive": [0.1, 1.0, 0.25, 1.0], "emissive_strength": 12.0},
    # procedural://cube faces put v = 0 at the bottom; the screen texture's row 0 is the top line.
    "terminal_screen": {"metallic": 0.0, "roughness": 0.45, "base_color": [0.01, 0.012, 0.012, 1.0],
                        "emissive": [1.0, 1.0, 1.0, 1.0], "emissive_strength": 4.0,
                        "textures": {"emissive": ("rtt://Terminal", "linear")},
                        "uv_transform": {"offset": [0.0, 1.0], "scale": [1.0, -1.0]}},
}
(ROOT / "materials" / "v2").mkdir(parents=True, exist_ok=True)
for name, m in MATS.items():
    scalars = {"metallic": m["metallic"], "roughness": m["roughness"]}
    vectors = {"base_color": m["base_color"]}
    if "emissive" in m:
        scalars["emissive_strength"] = m["emissive_strength"]
        vectors["emissive"] = m["emissive"]
    doc = {"$schema": "../../../../schemas/yun.mat.schema.json", "version": "1.0", "shader": "pbr_forward",
           "alpha_mode": "opaque", "double_sided": False, "scalars": scalars, "vectors": vectors}
    if "textures" in m:
        doc["textures"] = {k: {"path": p if p.startswith("rtt://") else TEX + p, "color_space": cs}
                           for k, (p, cs) in m["textures"].items()}
    if "uv_transform" in m:
        doc["uv_transform"] = m["uv_transform"]
    (ROOT / "materials" / "v2" / f"{name}.yun.mat.json").write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")
print(f"wrote {out} ({len(entities)} entities)")
