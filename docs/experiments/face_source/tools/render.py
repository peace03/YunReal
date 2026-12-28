"""Headless Cycles renders, same cameras / lights / lens for every head.
blender -b --factory-startup --disable-autoexec --python-exit-code 1 -P render.py -- <work> <out dir> <name,name..> [opts json]
opts: mode clay|skin, size, samples, views, crop"""
import json, math, os, sys
import bpy
import numpy as np

A = sys.argv[sys.argv.index("--") + 1:]
WORK, OUT, NAMES = A[0], A[1], A[2].split(",")
O = {"mode": "clay", "size": [640, 800], "samples": 64, "views": ["front", "q45", "side"], "tag": ""}
if len(A) > 3: O.update(json.loads(A[3]) if A[3].startswith("{") else json.load(open(A[3])))
os.makedirs(OUT, exist_ok=True)
Z2B = lambda v: np.c_[v[:, 0], -v[:, 2], v[:, 1]]  # Y up, +Z front -> Blender Z up, -Y front

bpy.ops.wm.read_factory_settings(use_empty=True)
S = bpy.context.scene
S.render.engine = "CYCLES"
prefs = bpy.context.preferences.addons["cycles"].preferences
if not O.get("cpu"): prefs.compute_device_type = "OPTIX"; prefs.get_devices()
for d in prefs.devices: d.use = d.type == "OPTIX"
S.cycles.device = "CPU" if O.get("cpu") else "GPU"; S.cycles.samples = O["samples"]; S.cycles.use_denoising = True
S.cycles.denoiser = "OPENIMAGEDENOISE"; S.cycles.seed = 42
S.render.resolution_x, S.render.resolution_y = O["size"]
if O.get("border"): S.render.use_border = S.render.use_crop_to_border = True; S.render.border_min_x, S.render.border_min_y, S.render.border_max_x, S.render.border_max_y = O["border"]
S.view_settings.view_transform = "AgX"; S.view_settings.look = "AgX - Medium High Contrast"; S.view_settings.exposure = O.get("exposure", 0.3)
S.render.image_settings.file_format = "PNG"
S.render.use_persistent_data = True
if O.get("grain"):  # the denoiser wipes out pores: mix part of the untouched samples back in
    S.view_layers[0].cycles.denoising_store_passes = True
    g = bpy.data.node_groups.new("grain", "CompositorNodeTree"); g.interface.new_socket("Image", in_out="OUTPUT", socket_type="NodeSocketColor"); S.compositing_node_group = g
    rl, mx, go = g.nodes.new("CompositorNodeRLayers"), g.nodes.new("ShaderNodeMix"), g.nodes.new("NodeGroupOutput"); mx.data_type = "RGBA"
    mx.inputs[0].default_value = O["grain"]; g.links.new(rl.outputs["Image"], mx.inputs[6]); g.links.new(rl.outputs["Noisy Image"], mx.inputs[7]); g.links.new(mx.outputs[2], go.inputs[0]); S.render.use_compositing = True


def mat(name, **kw):
    m = bpy.data.materials.new(name); m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    for k, v in kw.items(): b.inputs[k.replace("_", " ")].default_value = v
    return m


def mesh(name, v, f, material, smooth=True, attrs=None, sub=0):
    me = bpy.data.meshes.new(name)
    me.from_pydata(Z2B(v).tolist(), [], [[i for i in q if i >= 0] for q in f.tolist()]); me.update()
    if smooth: me.shade_smooth()
    for k, a in (attrs or {}).items():
        at = me.attributes.new(k, "FLOAT_COLOR" if a.ndim == 2 else "FLOAT", "POINT")
        at.data.foreach_set("color" if a.ndim == 2 else "value", a.astype("f4").ravel())
    me.materials.append(material)
    ob = bpy.data.objects.new(name, me); S.collection.objects.link(ob)
    if sub:
        mo = ob.modifiers.new("sub", "SUBSURF"); mo.levels = mo.render_levels = sub
    return ob


def area(name, loc, target, size, power, color=(1, 1, 1)):
    l = bpy.data.lights.new(name, "AREA"); l.shape = "DISK"; l.size = size; l.energy = power; l.color = color
    o = bpy.data.objects.new(name, l); o.location = loc; o.visible_glossy = name != "fill"; S.collection.objects.link(o)
    from mathutils import Vector
    o.rotation_euler = (Vector(target) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()


w = bpy.data.worlds.new("w"); S.world = w; w.use_nodes = True
w.node_tree.nodes["Background"].inputs[0].default_value = (0.42, 0.47, 0.53, 1); w.node_tree.nodes["Background"].inputs[1].default_value = 0.35
C = (0, 0.02, -0.02)
area("key", (-0.75, -1.25, 0.65), C, 0.6, 26, (1, 0.96, 0.91))
area("fill", (1.1, -1.1, 0.05), C, 1.0, 7, (0.9, 0.95, 1))
area("rim", (0.8, 1.0, 0.7), C, 0.9, 11)

cam = bpy.data.cameras.new("cam"); cam.lens = 85; cam.sensor_width = 36; cam.sensor_fit = "VERTICAL"; cam.sensor_height = 36
co = bpy.data.objects.new("cam", cam); S.collection.objects.link(co); S.camera = co


def aim(view):
    from mathutils import Vector
    ang = {"front": 0, "q45": 45, "side": 90, "eye": 8, "mouth": 0, "face": 0}[view]
    dist, tgt = 0.92, Vector((0, 0.03, -0.022))
    cam.lens = 85
    if view == "eye": cam.lens, tgt = 330, Vector((0.012, -0.02, 0.002))
    if view == "face": cam.lens, tgt = 150, Vector((0, -0.02, -0.03))
    a = math.radians(ang)
    if view in ("q45", "side"): tgt = Vector((0, {"q45": 0.05, "side": 0.075}[view], -0.022))
    co.location = tgt + Vector((-math.sin(a) * dist, -math.cos(a) * dist, 0.0))
    co.rotation_euler = (tgt - co.location).to_track_quat("-Z", "Y").to_euler()


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shading, shading2  # noqa: E402  (same folder)

for name in NAMES:
    z = np.load(os.path.join(WORK, name + ".npz"))
    objs = (shading2 if "fuzz" in z.files and O["mode"] == "skin" else shading).build(name, z, O, mesh, mat, S)
    for view in O["views"]:
        aim(view); S.render.filepath = os.path.join(OUT, "%s_%s%s.png" % (name, view, O["tag"]))
        bpy.ops.render.render(write_still=True)
    for o in objs: bpy.data.objects.remove(o, do_unlink=True)
