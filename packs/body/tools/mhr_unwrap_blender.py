"""Unwraps the neutral MHR LOD 1 mesh once along given seams (Phase J-2b). Offline authoring step, run by mhr_uv.py:

  blender --background --factory-startup --python-exit-code 1 --python mhr_unwrap_blender.py -- mesh.json uv.json

mesh.json: positions (cm), triangles, seams (vertex pairs). uv.json: one uv per triangle corner, v up; the charts have
a common scale and are packed by mhr_uv.py. Blender is only a tool here; nothing of it is shipped.
"""
import json
import sys

import bpy
import bmesh

source, target = sys.argv[sys.argv.index("--") + 1:][:2]
with open(source, encoding="utf-8") as f:
    doc = json.load(f)
mesh = bpy.data.meshes.new("mhr")
mesh.from_pydata([[c * 0.01 for c in p] for p in doc["positions"]], [], doc["triangles"])
obj = bpy.data.objects.new("mhr", mesh)
bpy.context.scene.collection.objects.link(obj)
bpy.context.view_layer.objects.active = obj
obj.select_set(True)
mesh.uv_layers.new(name="uv")
bm = bmesh.new()
bm.from_mesh(mesh)
bm.verts.ensure_lookup_table()
for a, b in doc["seams"]:
    edge = bm.edges.get((bm.verts[a], bm.verts[b]))
    if edge is None:
        raise SystemExit(f"seam edge {a}-{b} is not in the mesh")
    edge.seam = True
bm.to_mesh(mesh)
bm.free()
bpy.ops.object.mode_set(mode="EDIT")
bpy.ops.mesh.select_all(action="SELECT")
if "FINISHED" not in bpy.ops.uv.unwrap(method="ANGLE_BASED", fill_holes=True, margin=0.0):
    raise SystemExit("unwrap failed")
bpy.ops.uv.select_all(action="SELECT")
bpy.ops.uv.average_islands_scale()
bpy.ops.object.mode_set(mode="OBJECT")
layer = mesh.uv_layers["uv"].data
if len(mesh.polygons) != len(doc["triangles"]):
    raise SystemExit("Blender dropped triangles")
corners = []
for poly, tri in zip(mesh.polygons, doc["triangles"]):
    if list(poly.vertices) != tri:
        raise SystemExit("triangle order changed")
    corners.append([[layer[i].uv[0], layer[i].uv[1]] for i in poly.loop_indices])
with open(target, "w", encoding="utf-8") as f:
    json.dump(corners, f)
