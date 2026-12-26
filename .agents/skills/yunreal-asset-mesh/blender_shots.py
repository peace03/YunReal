"""Headless Blender template: declarative PROPS / SHOTS tables and one shared factory per table.

  blender -b --factory-startup --python-exit-code 1 -P blender_shots.py -- --out <dir>
Writes <dir>/scene.blend and one <dir>/<shot>.png per SHOTS row. Edit the tables, not the factories.
(Structure idea after nano-code2video in NVlabs/nanolize, Apache-2.0; own code.)
"""
import argparse
import os
import random
import sys

import bpy
from mathutils import Vector

SEED = 42  # fixed: the same tables must give the same scene and pixels

PROPS = [
    # id, mesh, location, size (xyz), linear RGB; "scatter": n copies placed by the seeded PRNG
    {"id": "floor", "mesh": "cube", "at": (0, 0, -0.05), "size": (8, 8, 0.1), "color": (0.18, 0.18, 0.18)},
    {"id": "crate", "mesh": "cube", "at": (0, 0, 0.5), "size": (1, 1, 1), "color": (0.45, 0.22, 0.08)},
    {"id": "pebble", "mesh": "sphere", "at": (0, 0, 0.12), "size": (0.24, 0.24, 0.24), "color": (0.1, 0.2, 0.4),
     "scatter": 12},
]
SHOTS = [
    # id, camera location, look-at point, lens (mm)
    {"id": "S1_wide", "from": (6, -6, 4), "at": (0, 0, 0.3), "lens": 35},
    {"id": "S2_close", "from": (2, -2.5, 1.4), "at": (0, 0, 0.5), "lens": 50},
]
ADD = {"cube": lambda: bpy.ops.mesh.primitive_cube_add(size=1),
       "sphere": lambda: bpy.ops.mesh.primitive_uv_sphere_add(radius=0.5)}


def material(name, rgb):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    m.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (*rgb, 1)
    return m


def make_prop(row, rng):
    mat = material(row["id"], row["color"])
    for i in range(row.get("scatter", 1)):
        ADD[row["mesh"]]()
        o = bpy.context.object
        o.name = f"{row['id']}_{i}" if "scatter" in row else row["id"]
        x, y, z = row["at"]
        if "scatter" in row:
            x, y = x + rng.uniform(-3, 3), y + rng.uniform(-3, 3)
        o.location, o.scale = (x, y, z), row["size"]
        o.data.materials.append(mat)


def make_camera(row):
    cam = bpy.data.objects.new(row["id"], bpy.data.cameras.new(row["id"]))
    bpy.context.collection.objects.link(cam)
    cam.data.lens = row["lens"]
    cam.location = row["from"]
    cam.rotation_euler = (Vector(row["at"]) - Vector(row["from"])).to_track_quat("-Z", "Y").to_euler()
    return cam


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    out = os.path.abspath(ap.parse_args(sys.argv[sys.argv.index("--") + 1:]).out)
    os.makedirs(out, exist_ok=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    rng = random.Random(SEED)
    for row in PROPS:
        make_prop(row, rng)
    scene = bpy.context.scene
    sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN"))
    sun.data.energy, sun.rotation_euler = 3.0, (0.8, 0.2, 0.6)
    scene.collection.objects.link(sun)
    scene.render.engine = "CYCLES"  # CPU path tracer: no window, no GPU
    scene.cycles.device, scene.cycles.seed, scene.cycles.samples = "CPU", SEED, 16
    scene.render.resolution_x, scene.render.resolution_y = 960, 540
    cameras = {row["id"]: make_camera(row) for row in SHOTS}
    scene.camera = cameras[SHOTS[0]["id"]]
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(out, "scene.blend"))
    for shot, cam in cameras.items():
        scene.camera = cam
        scene.render.filepath = os.path.join(out, shot + ".png")
        bpy.ops.render.render(write_still=True)


main()
