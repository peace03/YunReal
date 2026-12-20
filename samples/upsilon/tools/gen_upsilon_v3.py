"""Item 196 (Phase C3) Upsilon v3: the v2 route (entry corridor -> pressure door B-2 -> machine room ->
terminal room) turned into an intro / escape vertical slice with a hearing-driven stalker.

  * The corridor's dead end becomes airlock A-1 (PressureDoor released by the terminal cable plug) and a
    small red-lit airlock bay: plug the cable -> the airlock cycles open -> run back down the corridor.
  * AiNavigation (Recast tiles rebuilt when door leaves move, RVO2 avoidance), an AiDirector woken by
    door B-2 (tension, access denial, hints) and one AiStalker patrolling the machine / terminal rooms.
    It hears footsteps, door cycles and impacts through the acoustic BVH (walls and closed leaves
    attenuate), investigates, searches, chases on sight and returns to its patrol.
  * The stalker body is a self-generated CSG recipe (assets/recipes/stalker_body.json, written here and
    built by --build-mesh through mesh.generate). No third-party or original-game assets.

The v2 scene file is read, not modified. Run:
  python -P samples/upsilon/tools/gen_upsilon_v3.py [--build-mesh [--exe <yunreal_player>]]
"""
import argparse
import json
import math
import os
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
REPO = ROOT.parents[1]
M = "materials/v2/"
MESH = "assets/meshes/"
H = 3.0


# --- Stalker body recipe (feet at the origin, facing -Z) -------------------------------------------
def limb(a, b, r0, r1, seg=14):
    """A tapered cylinder from point a (radius r0) to point b (radius r1)."""
    d = [b[i] - a[i] for i in range(3)]
    n = math.sqrt(sum(c * c for c in d))
    dx, dy, dz = (c / n for c in d)
    # cylinder along +Y; Euler X then Z: +Y -> (-cos(ax) sin(cz), cos(ax) cos(cz), sin(ax)).
    ax = math.degrees(math.asin(max(-1.0, min(1.0, dz))))
    cz = math.degrees(math.atan2(-dx, dy))
    mid = [(a[i] + b[i]) / 2 for i in range(3)]
    cyl = {"op": "cylinder", "radius": r0, "radius_top": r1, "height": n, "segments": seg}
    return {"op": "translate", "offset": mid,
            "children": [{"op": "rotate", "degrees": [ax, 0.0, cz], "children": [cyl]}]}


def blob(center, radius, scale, seg=18):
    return {"op": "translate", "offset": list(center),
            "children": [{"op": "scale", "factor": list(scale),
                          "children": [{"op": "sphere", "radius": radius, "segments": seg}]}]}


def box(center, size, rot=(0, 0, 0)):
    inner = {"op": "box", "size": list(size)}
    if any(rot):
        inner = {"op": "rotate", "degrees": list(rot), "children": [inner]}
    return {"op": "translate", "offset": list(center), "children": [inner]}


def stalker_recipe():
    """A gaunt, hunched maintenance-frame creature (~1.85 m): sinew limbs over a plated cage, a single
    lamp eye and hoses from the skull into the back."""
    flesh, plates, hoses = [], [], []
    flesh += [blob((0, 0.95, 0.0), 0.14, (1.3, 0.8, 1.0)),            # pelvis
              limb((0, 0.95, 0.0), (0, 1.42, -0.12), 0.075, 0.1),      # spine, hunched forward
              blob((0, 1.4, -0.1), 0.2, (1.15, 1.2, 0.85)),            # rib cage
              limb((-0.27, 1.53, -0.13), (0.27, 1.53, -0.13), 0.055, 0.055),
              limb((0, 1.56, -0.14), (0, 1.68, -0.27), 0.05, 0.04),    # neck
              blob((0, 1.71, -0.33), 0.11, (0.85, 0.95, 1.4))]         # elongated skull
    for sx in (-1.0, 1.0):
        sh, el, wr = (0.28 * sx, 1.53, -0.13), (0.36 * sx, 1.13, -0.2), (0.33 * sx, 0.74, -0.33)
        flesh += [limb(sh, el, 0.048, 0.04), limb(el, wr, 0.04, 0.03), blob(el, 0.045, (1, 1, 1), 12),
                  blob(sh, 0.06, (1, 1, 1), 12)]
        for k, fx in enumerate((-0.035, 0.0, 0.035)):  # long fingers
            tip = (wr[0] + fx * sx, 0.5 + 0.03 * k, wr[2] - 0.06)
            flesh.append(limb(wr, tip, 0.014, 0.006, 8))
        hip, knee, ankle = (0.13 * sx, 0.95, 0.0), (0.16 * sx, 0.5, -0.09), (0.15 * sx, 0.05, 0.04)
        flesh += [limb(hip, knee, 0.065, 0.05), limb(knee, ankle, 0.05, 0.035), blob(knee, 0.055, (1, 1, 1), 12)]
        plates += [box((0.15 * sx, 0.035, -0.03), (0.11, 0.07, 0.24)),                 # boots
                   box((0.3 * sx, 1.6, -0.13), (0.16, 0.05, 0.2), (0, 0, -25 * sx)),  # shoulder plates
                   box((0.16 * sx, 0.53, -0.15), (0.09, 0.14, 0.04), (-10, 0, 0))]     # knee guards
    # Curved cuirass: the front of an ellipsoid shell around the rib cage.
    cuirass = {"op": "difference", "children": [
        {"op": "intersection", "children": [blob((0, 1.42, -0.1), 0.2, (1.25, 1.3, 1.02), 24),
                                            box((0, 1.42, -0.27), (0.6, 0.48, 0.34))]},
        blob((0, 1.42, -0.1), 0.2, (1.13, 1.2, 0.9), 24)]}
    plates += [cuirass,
               blob((0, 1.79, -0.34), 0.1, (0.55, 0.45, 1.45), 16),     # skull crest
               box((0, 1.0, 0.12), (0.26, 0.2, 0.05))]                   # back pack
    hoses += [limb((0.05, 1.74, -0.22), (0.07, 1.2, 0.16), 0.018, 0.018, 10),
              limb((-0.05, 1.74, -0.22), (-0.08, 1.1, 0.16), 0.018, 0.018, 10),
              limb((0.0, 1.3, 0.12), (0.0, 1.0, 0.16), 0.025, 0.025, 10)]
    eye = {"op": "translate", "offset": [0, 1.73, -0.48], "children": [{"op": "sphere", "radius": 0.028, "segments": 14}]}
    # One part per plate / hose: separate solids in one part are lint "disconnected" islands.
    parts = [("flesh", "sinew", {"op": "union", "children": flesh})]
    parts += [(f"plate{i}", "plate", p) for i, p in enumerate(plates)]
    parts += [(f"hose{i}", "hose", h) for i, h in enumerate(hoses)]
    parts.append(("eye", "lamp", eye))
    names = [n for n, _, _ in parts]
    return {"segments": 16,
            "materials": {"sinew": {"base_color": [0.075, 0.06, 0.055, 1], "metallic": 0.0, "roughness": 0.32},
                          "plate": {"base_color": [0.14, 0.15, 0.15, 1], "metallic": 0.85, "roughness": 0.45},
                          "hose": {"base_color": [0.03, 0.03, 0.032, 1], "metallic": 0.0, "roughness": 0.6},
                          "lamp": {"base_color": [0.5, 0.9, 1.0, 1], "metallic": 0.0, "roughness": 0.2,
                                   "emissive": [2.0, 7.0, 9.0]}},
            "lint": {"require_ground": False,
                     "allowed_overlaps": [[a, b] for i, a in enumerate(names) for b in names[i + 1:]]},
            "parts": [{"name": n, "material": m, "shape": sh} for n, m, sh in parts]}


# --- Scene edit helpers -----------------------------------------------------------------------------
def load_v2():
    return json.loads((ROOT / "upsilon_v2.yun.scene.json").read_text(encoding="utf-8"))


class Scene:
    def __init__(self, doc):
        self.doc = doc
        self.entities = doc["entities"]

    def find(self, eid):
        return next(e for e in self.entities if e["id"] == eid)

    def remove(self, eid):
        self.entities[:] = [e for e in self.entities if e["id"] != eid and e.get("parent") != eid]

    def ent(self, eid, components, parent=None, tags=None):
        e = {"id": eid, "components": components}
        if parent:
            e["parent"] = parent
        if tags:
            e["tags"] = tags
        self.entities.append(e)
        return eid

    def mesh(self, eid, path, pos=(0, 0, 0), rot=(0, 0, 0), scale=(1, 1, 1), material=None, parent=None,
             shadows=True):
        mr = {"mesh": path, "cast_shadows": shadows, "visible": True}
        if material:
            mr["material"] = material
        return self.ent(eid, {"Transform": {"position": list(pos), "rotation_euler_deg": list(rot),
                                            "scale": list(scale)}, "MeshRenderer": mr}, parent=parent)

    def static_box(self, eid, center, half, material=M + "base_dark.yun.mat.json", transmission=-40.0,
                   visible=True):
        self.ent(eid, {"Transform": {"position": list(center)},
                       "RigidBody": {"motion_type": "static", "mass": 0.0},
                       "Collider": {"shape": "box", "half_extents": list(half), "friction": 0.8,
                                    "acoustic_absorption": 0.08, "acoustic_transmission_db": transmission}},
                 tags=["static"])
        if visible:
            self.mesh(f"{eid}Mesh", "procedural://cube", scale=(2 * half[0], 2 * half[1], 2 * half[2]),
                      material=material, parent=eid)

    def light(self, eid, pos, color, lumens, radius, parent=None):
        self.ent(eid, {"Transform": {"position": list(pos)},
                       "PointLight": {"color": list(color), "intensity_lumens": lumens, "radius": radius}},
                 parent=parent)


def build_scene():
    s = Scene(load_v2())
    s.doc["settings"]["seed"] = 196

    # v2 left the floor open under the B-2 bulkhead (z -9.6 .. -10.15) and the terminal-room arch
    # (-18.0 .. -18.15): nothing walked through there. The slice crosses both, so they get sills.
    s.static_box("DoorB2Sill", (0.0, -0.1, -9.875), (1.6, 0.1, 0.3), visible=False)
    s.static_box("TerminalSill", (0.0, -0.1, -18.075), (2.5, 0.1, 0.1), visible=False)

    # --- Airlock A-1 replaces the corridor's dead end (bulkhead z = 4.2, bay z 4.35 .. 7.2) ----------
    s.remove("CorridorEnd")
    s.static_box("AirlockBulkheadL", (-1.175, H / 2, 4.2), (0.525, H / 2, 0.15))
    s.static_box("AirlockBulkheadR", (1.175, H / 2, 4.2), (0.525, H / 2, 0.15))
    s.static_box("AirlockBulkheadTop", (0.0, (2.0 + H) / 2, 4.2), (0.65, (H - 2.0) / 2, 0.15))
    s.static_box("AirlockSill", (0.0, -0.1, 4.2), (1.7, 0.1, 0.15), visible=False)
    s.static_box("AirlockFloor", (0.0, -0.1, 5.8), (1.5, 0.1, 1.45), visible=False)
    s.static_box("AirlockCeiling", (0.0, H + 0.1, 5.8), (1.5, 0.1, 1.6))
    s.static_box("AirlockWallL", (-1.6, H / 2, 5.8), (0.1, H / 2, 1.45))
    s.static_box("AirlockWallR", (1.6, H / 2, 5.8), (0.1, H / 2, 1.45))
    s.static_box("AirlockBack", (0.0, H / 2, 7.35), (1.7, H / 2, 0.1))
    for i, z in enumerate((5.0, 7.0)):
        s.mesh(f"AirlockPlate{i}", MESH + "floor_plate.glb", (0.0, 0.0, z - 1.0), material=M + "floor_grate.yun.mat.json",
               shadows=False)
    for side, x, ry in (("L", -1.5, 90), ("R", 1.5, -90)):
        for i in range(2):
            s.mesh(f"AirlockPanel{side}{i}", MESH + "rib_panel.glb", (x, 0.0, 6.9 - 1.2 * i), (0, ry, 0),
                   material=M + "hull_panel.yun.mat.json")
    # Frame faces the corridor (the B-2 frame faces +Z, so this one turns 180 deg); leaves slide over it.
    s.mesh("AirlockFrame", MESH + "pressure_door_frame.glb", (0.0, 0.0, 4.0), (0, 180, 0))
    for side, sx in (("A", 1.0), ("B", -1.0)):
        leaf = f"AirlockLeaf{side}"
        s.ent(leaf, {"Transform": {"position": [0.335 * sx, 1.03, 3.7]},
                     "RigidBody": {"motion_type": "dynamic", "mass": 140.0, "linear_damping": 0.4,
                                   "angular_damping": 0.4, "ccd": True},
                     "Collider": {"shape": "box", "half_extents": [0.33, 1.0, 0.05], "friction": 0.15,
                                  "acoustic_transmission_db": -45.0}}, tags=["door"])
        s.mesh(f"{leaf}Mesh", MESH + "pressure_door_leaf.glb", rot=(0, 180, 0), parent=leaf)
    s.mesh("AirlockStatusHousing", MESH + "status_housing.glb", (0, 2.42, 3.56), (0, 180, 0), (2, 2, 2))
    for i, (name, mat) in enumerate((("AirlockLampLocked", "lamp_red"), ("AirlockLampBusy", "lamp_amber"),
                                     ("AirlockLampOpen", "lamp_green"))):
        s.mesh(name, "procedural://uv_sphere", (0.26 - 0.26 * i, 2.42, 3.48), scale=(0.15, 0.15, 0.15),
               material=M + f"{mat}.yun.mat.json", shadows=False)
    s.light("AirlockStatusLight", (0, 2.35, 3.4), (1.0, 0.1, 0.05), 380.0, 3.2)
    for side, sx in (("L", -1.0), ("R", 1.0)):
        s.ent(f"AirlockSteam{side}", {"Transform": {"position": [0.78 * sx, 2.05, 3.62]},
                                      "ParticleEmitter": {"rate_per_sec": 160.0, "lifetime_sec": 1.2,
                                                          "start_speed": 1.0, "start_size": 0.14,
                                                          "start_color": [0.8, 0.82, 0.86, 0.28],
                                                          "gravity": [0.0, 0.5, 0.0], "max_particles": 384,
                                                          "enabled": False}})
    s.ent("DoorA1", {"Transform": {"position": [0.0, 1.0, 3.7], "scale": [1.3, 2.0, 0.25]},
                     "PressureDoor": {"leaf_a": "AirlockLeafA", "leaf_b": "AirlockLeafB", "axis": [1.0, 0.0, 0.0],
                                      "travel_m": 0.7, "open_speed_mps": 0.35, "motor_force_n": 9000.0,
                                      "motor_hz": 4.0, "trigger": "CablePlug", "equalize_s": 2.0, "unlock_s": 0.6,
                                      "steam": ["AirlockSteamL", "AirlockSteamR"],
                                      "status_lights": ["AirlockStatusLight"],
                                      "status_lamps": ["AirlockLampLocked", "AirlockLampBusy", "AirlockLampOpen"]}})
    # Red emergency wash in the bay (seen through the opening leaves as the escape cue).
    s.light("AirlockRed", (0.0, 2.6, 6.0), (1.0, 0.12, 0.06), 900.0, 4.5)
    s.mesh("AirlockLamp", MESH + "lamp_cage.glb", (0, 2.95, 6.0))
    s.ent("ViewAirlock", {"Transform": {"position": [0.0, 1.6, 0.8], "rotation_euler_deg": [-4.0, 180.0, 0.0]},
                          "Camera": {"fov_deg": 70.0, "primary": False}})

    # --- AI: navigation, director, stalker ----------------------------------------------------------
    s.ent("AiNav", {"AiNavigation": {"enabled": True, "rebuild": "tiles", "avoidance": "rvo2",
                                     "max_tiles_per_step": 1}})
    s.ent("Director", {"AiDirector": {"enabled": True, "seed": 196, "player": "Player", "wake_door": "DoorB2"}})
    # Pump housing in the machine room's middle: the stalker's loop runs around it and it blocks sight
    # (static boxes are sight / sound occluders), so the room can be crossed on the far side of it.
    s.static_box("PumpHousing", (0.0, 0.9, -14.2), (0.6, 0.9, 1.1), material=M + "hull_plain.yun.mat.json")
    s.mesh("PumpCap", "procedural://cylinder", (0.0, 1.86, -14.2), scale=(0.9, 0.12, 0.9),
           material=M + "pipe_steel.yun.mat.json")
    s.mesh("PumpRiser", "procedural://cylinder", (0.3, 2.4, -14.75), scale=(0.22, 1.0, 0.22),
           material=M + "pipe_rust.yun.mat.json")
    s.mesh("PumpBand", "procedural://cube", (0.0, 1.1, -13.08), scale=(1.22, 0.08, 0.04),
           material=M + "valve_red.yun.mat.json", shadows=False)

    # Machine-room loop; the terminal room is only entered when a noise or a director hint calls.
    patrol = [("PatrolA", (-1.9, 0.0, -11.6)), ("PatrolB", (-2.1, 0.0, -16.9)),
              ("PatrolC", (1.9, 0.0, -16.8)), ("PatrolD", (2.0, 0.0, -13.6))]
    for eid, pos in patrol:
        s.ent(eid, {"Transform": {"position": list(pos)}})
    s.ent("Stalker", {"Transform": {"position": [-1.2, 0.0, -15.2], "rotation_euler_deg": [0.0, 0.0, 0.0]},
                      "AiStalker": {"enabled": True, "seed": 3, "patrol": [p for p, _ in patrol],
                                    "body": "StalkerBody", "walk_speed_mps": 1.0, "run_speed_mps": 2.9,
                                    "sight_range_m": 7.5}})  # dark base: short sight, hearing leads
    s.mesh("StalkerBody", MESH + "stalker_body.glb", parent="Stalker")
    s.light("StalkerEye", (0.0, 1.73, -0.56), (0.45, 0.85, 1.0), 70.0, 2.4, parent="StalkerBody")

    # --- Terminal: airlock and motion-tracker lines -------------------------------------------------
    screen = s.find("TerminalScreen")["components"]["DiegeticScreen"]
    screen["lines"] = [
        "#UPSILON  PRESSURE CONTROL  B-2",
        "=  STATUS                                ",
        "DOOR B-2      {DoorB2.state}",
        "LEAVES        {DoorB2.open}  {DoorB2.bar:14}",
        "VALVE V-7     {ValveWheel.done}  {ValveWheel.value} turns",
        "CABLE LINK    {CablePlug.done}",
        "AIRLOCK A-1   {DoorA1.state}",
        "",
        "!MOTION B     {Stalker.state}",
        "!PROXIMITY    {Director.bar:14}",
        "",
        "> link cable -> cycle airlock A-1",
    ]
    out = ROOT / "upsilon_v3.yun.scene.json"
    out.write_text(json.dumps(s.doc, indent=1) + "\n", encoding="utf-8")
    print(f"wrote {out} ({len(s.entities)} entities)")


def build_mesh(exe):
    sys.path.insert(0, str(REPO / "scripts"))
    from perf_gate import Player  # noqa: E402
    log = os.path.join(os.environ.get("TEMP", "."), "c3_build_stalker.log")
    scene = str(ROOT / "upsilon_core.yun.scene.json")
    pl = Player(exe, str(REPO), scene, 640, 360, False, log)
    try:
        pl.call("scene.load", {"scene_path": scene})
        r = json.loads(pl.call("mesh.generate", {"recipe_path": "assets/recipes/stalker_body.json",
                                                 "output_path": "assets/meshes/stalker_body.glb",
                                                 "overwrite": True, "strict": False}))
        print(f"stalker_body: {r.get('triangle_count')} tris, lint ok={r.get('ok')}, "
              f"defects={[(d.get('type'), d.get('part'), d.get('value')) for d in r.get('lint', {}).get('defects', [])]}")
    finally:
        pl.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-mesh", action="store_true")
    ap.add_argument("--exe", default=str(REPO / "build" / "windows-msvc-release" / "apps" / "yunreal_player" /
                                         "yunreal_player.exe"))
    a = ap.parse_args()
    recipe = ROOT / "assets" / "recipes" / "stalker_body.json"
    recipe.write_text(json.dumps(stalker_recipe(), indent=1) + "\n", encoding="utf-8")
    if a.build_mesh:
        build_mesh(a.exe)
    build_scene()


if __name__ == "__main__":
    main()
