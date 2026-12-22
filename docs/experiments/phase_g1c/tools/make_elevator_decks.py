"""Item 236: writes the two demo levels that share one elevator car (samples/upsilon/elevator_deck_*.yun.scene.json).

The car (entity ElevatorCar, the transition anchor) sits at a different place and yaw in each level, so a
transition that kept world coordinates instead of anchor-relative ones would be visible at once.
Usage: python docs/experiments/phase_g1c/tools/make_elevator_decks.py
"""
import json
import math
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[4]
OUT = ROOT / "samples" / "upsilon"
M = "materials/v2/{}.yun.mat.json"


class Deck:
    def __init__(self, origin, yaw):
        self.o, self.yaw, self.e = origin, yaw, []

    def at(self, p):
        a = math.radians(self.yaw)
        x, y, z = p
        return [round(self.o[0] + x * math.cos(a) + z * math.sin(a), 5), round(self.o[1] + y, 5),
                round(self.o[2] - x * math.sin(a) + z * math.cos(a), 5)]

    def tr(self, p, pitch=0.0):
        return {"position": self.at(p), "rotation_euler_deg": [pitch, self.yaw, 0.0]}

    def add(self, id_, comps, **extra):
        self.e.append({"id": id_, "components": comps, **extra})

    def cube(self, id_, half, mat, parent, pos=(0, 0, 0)):
        self.add(f"{parent}__{id_}", {
            "Transform": {"position": list(pos), "scale": [2 * h for h in half]},
            "MeshRenderer": {"mesh": "procedural://cube", "material": M.format(mat), "cast_shadows": True, "visible": True},
        }, parent=parent)

    def box(self, id_, p, half, mat):
        self.add(id_, {"Transform": self.tr(p), "RigidBody": {"motion_type": "static", "mass": 0.0},
                       "Collider": {"shape": "box", "half_extents": list(half), "friction": 0.8}})
        self.cube("Mesh", half, mat, id_)

    def light(self, id_, p, color, lumens, radius):
        # Point lights are unshadowed: one that reached the car would tint it and give the swap away.
        if p[2] < 0:
            radius = round(min(radius, math.hypot(max(0.0, abs(p[0]) - 1.3), -p[2] - 1.45)), 3)
        self.add(id_, {"Transform": self.tr(p), "PointLight": {"color": color, "intensity_lumens": lumens, "radius": radius}})

    def prop(self, id_, p, mesh, scale=(1, 1, 1), material=None, yaw=0.0):
        t = self.tr(p)
        t["rotation_euler_deg"][1] += yaw
        t["scale"] = list(scale)
        mr = {"mesh": mesh, "cast_shadows": True, "visible": True}
        if material:
            mr["material"] = M.format(material)
        self.add(id_, {"Transform": t, "MeshRenderer": mr})

    def car(self):
        """Identical in both levels: interior 2.4 x 2.4 x 2.5 m, door on local -Z."""
        self.add("ElevatorCar", {"Transform": self.tr((0, 0, 0))})
        self.box("CarFloor", (0, -0.05, 0), (1.3, 0.05, 1.3), "floor_grate")
        self.box("CarCeiling", (0, 2.55, 0), (1.3, 0.05, 1.3), "base_dark")
        self.box("CarWallL", (-1.25, 1.25, 0), (0.05, 1.25, 1.3), "hull_panel")
        self.box("CarWallR", (1.25, 1.25, 0), (0.05, 1.25, 1.3), "hull_panel")
        self.box("CarWallBack", (0, 1.25, 1.25), (1.3, 1.25, 0.05), "hull_panel")
        self.box("CarJambL", (-1.0, 1.25, -1.25), (0.2, 1.25, 0.05), "hull_plain")
        self.box("CarJambR", (1.0, 1.25, -1.25), (0.2, 1.25, 0.05), "hull_plain")
        self.box("CarLintel", (0, 2.32, -1.25), (0.8, 0.2, 0.05), "hull_plain")
        self.box("CarSill", (0, -0.05, -1.45), (1.3, 0.05, 0.15), "base_dark")
        self.light("CarLight", (0, 2.3, 0.2), [1.0, 0.93, 0.82], 620.0, 5.0)
        self.prop("CarLamp", (0, 2.47, 0.2), "procedural://cube", (0.9, 0.03, 0.18), "lamp_amber")
        for name, x in (("LeafA", 0.41), ("LeafB", -0.41)):
            self.add(name, {"Transform": self.tr((x, 1.08, -1.38)),
                            "RigidBody": {"motion_type": "dynamic", "mass": 120.0, "linear_damping": 0.4, "angular_damping": 0.4},
                            "Collider": {"shape": "box", "half_extents": [0.405, 1.05, 0.03], "friction": 0.1}})
            self.cube("Mesh", (0.405, 1.05, 0.03), "hull_panel", name)
            self.cube("Stripe", (0.4, 0.05, 0.034), "crate", name, (0, -0.1, 0))
        a = math.radians(self.yaw)
        self.add("CarDoor", {"Transform": self.tr((0, 1.08, -1.38)), "PressureDoor": {
            "leaf_a": "LeafA", "leaf_b": "LeafB", "axis": [round(math.cos(a), 6), 0.0, round(-math.sin(a), 6)],
            "travel_m": 0.76, "open_speed_mps": 0.9, "motor_force_n": 9000.0, "equalize_s": 0.2, "unlock_s": 0.2}})
        # Feet at the car centre, looking through the door.
        self.add("Player", {"Transform": self.tr((0, 1.6, 0.7)),
                            "Camera": {"fov_deg": 70.0, "near_plane": 0.05, "far_plane": 200.0, "primary": True},
                            "CharacterController": {"radius": 0.3, "height": 1.75, "eye_height": 1.6},
                            "AudioListener": {"active": True}})

    def save(self, name, fog):
        self.add("Systems", {
            "PostProcessVolume": {"bloom_enabled": True, "bloom_intensity": 0.2, "taa_enabled": True, "exposure_ev": 1.2,
                                  "volumetric_fog_enabled": True, "fog_density": fog, "gtao_radius": 0.8,
                                  "gtao_intensity": 1.2, "surface_detail": 1.0},
            "SkyAtmosphere": {"ibl_intensity": 0.12, "sky_intensity": 0.0}})
        doc = {"version": "1.0", "settings": {"fixed_dt": 1 / 60, "seed": 236, "gravity": [0.0, -9.81, 0.0]}, "entities": self.e}
        path = OUT / f"elevator_{name}.yun.scene.json"
        path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8", newline="\n")
        print(path.relative_to(ROOT), len(self.e))


def front_wall(d, half_w, height, mat):
    side = (half_w - 0.8) / 2
    for s, n in ((-1, "L"), (1, "R")):
        d.box(f"Front{n}", (s * (0.8 + side), height / 2, -1.55), (side, height / 2, 0.06), mat)
    d.box("FrontTop", (0, (height + 2.12) / 2, -1.55), (0.8, (height - 2.12) / 2, 0.06), mat)


def deck_a():
    """Narrow amber service corridor."""
    d = Deck((0.0, 0.0, 0.0), 0.0)
    d.car()
    front_wall(d, 1.6, 3.0, "hull_plain")
    d.box("Floor", (0, -0.05, -8.6), (1.7, 0.05, 7.0), "floor_grate")
    d.box("Ceiling", (0, 3.05, -8.6), (1.7, 0.05, 7.0), "base_dark")
    d.box("WallL", (-1.65, 1.5, -8.6), (0.05, 1.5, 7.0), "hull_panel")
    d.box("WallR", (1.65, 1.5, -8.6), (0.05, 1.5, 7.0), "hull_panel")
    d.box("End", (0, 1.5, -15.65), (1.7, 1.5, 0.05), "pipe_rust")
    for i, z in enumerate((-5.0, -8.2, -11.4, -14.4)):
        d.light(f"Amber{i}", (0, 2.6, z), [1.0, 0.55, 0.2], 620.0, 6.0)
        d.prop(f"AmberLamp{i}", (0, 2.95, z), "procedural://cube", (0.5, 0.05, 0.14), "lamp_amber")
        d.prop(f"Rib{i}", (-1.52, 1.5, z - 1.6), "procedural://cube", (0.16, 3.0, 0.2), "base_dark")
        d.prop(f"RibR{i}", (1.52, 1.5, z - 1.6), "procedural://cube", (0.16, 3.0, 0.2), "base_dark")
    d.prop("PipeL", (-1.45, 2.6, -8.6), "procedural://cube", (0.12, 0.12, 13.8), "pipe_steel")
    d.prop("PipeR", (1.42, 2.72, -8.6), "procedural://cube", (0.16, 0.16, 13.8), "pipe_rust")
    d.box("CrateA", (1.1, 0.35, -5.4), (0.35, 0.35, 0.35), "crate")
    d.box("CrateB", (1.15, 0.3, -6.3), (0.3, 0.3, 0.3), "crate")
    d.prop("Valve", (-1.55, 1.3, -4.6), "assets/meshes/valve_wheel.glb", yaw=90.0)
    d.save("deck_a", 0.02)


def deck_b():
    """Wide teal machine hall; the car stands elsewhere and is turned by 90 degrees."""
    d = Deck((40.0, -12.0, 25.0), 90.0)
    d.car()
    front_wall(d, 6.0, 5.0, "hull_panel")
    d.box("Floor", (0, -0.05, -11.6), (6.1, 0.05, 10.0), "floor_grate")
    d.box("Ceiling", (0, 5.05, -11.6), (6.1, 0.05, 10.0), "base_dark")
    d.box("WallL", (-6.05, 2.5, -11.6), (0.05, 2.5, 10.0), "hull_panel")
    d.box("WallR", (6.05, 2.5, -11.6), (0.05, 2.5, 10.0), "hull_panel")
    d.box("End", (0, 2.5, -21.65), (6.1, 2.5, 0.05), "hull_plain")
    for i, z in enumerate((-5.5, -10.0, -14.5, -19.0)):
        for s, n in ((-1, "L"), (1, "R")):
            d.box(f"Column{n}{i}", (s * 3.0, 2.5, z), (0.28, 2.5, 0.28), "base_dark")
            d.light(f"Teal{n}{i}", (s * 1.9, 3.8, z - 1.0), [0.25, 0.85, 1.0], 900.0, 8.0)
            d.prop(f"TealLamp{n}{i}", (s * 3.0, 3.6, z + 0.3), "procedural://cube", (0.12, 0.7, 0.05), "lamp_green")
    d.prop("Core", (0, 1.6, -15.0), "procedural://cylinder", (1.7, 3.2, 1.7), "pipe_steel")
    d.prop("CoreGlow", (0, 2.0, -15.0), "procedural://cylinder", (1.76, 0.18, 1.76), "lamp_green")
    d.light("CoreLight", (0, 2.2, -13.4), [0.3, 1.0, 0.7], 1400.0, 9.0)
    d.prop("Console", (-1.6, 0.0, -6.8), "assets/meshes/terminal_console.glb", yaw=25.0)
    d.prop("PistonL", (4.6, 0.4, -7.5), "assets/meshes/piston_cylinder.glb", (1.6, 1.6, 1.6))
    d.save("deck_b", 0.02)


deck_a()
deck_b()
