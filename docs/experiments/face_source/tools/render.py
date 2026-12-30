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
if O.get("light") == "three":  # portrait set: key 45 degrees to the side and above, weak fill, strong light from behind on the other side
    w.node_tree.nodes["Background"].inputs[1].default_value = O.get("world", 0.10)
    area("key", (-0.95, -0.95, 0.95), C, 0.5, O.get("key", 38), (1, 0.95, 0.89)); area("fill", (1.15, -1.15, 0.0), C, 1.2, O.get("fill", 3.2), (0.88, 0.94, 1)); area("rim", (0.85, 1.05, 0.62), C, 0.5, O.get("rim", 26), (0.94, 0.97, 1)); area("rim2", (-1.05, 0.95, 0.45), C, 0.4, O.get("rim2", 12), (0.94, 0.97, 1))
else:
    area("key", (-0.75, -1.25, 0.65), C, 0.6, 26, (1, 0.96, 0.91)); area("fill", (1.1, -1.1, 0.05), C, 1.0, 7, (0.9, 0.95, 1)); area("rim", (0.8, 1.0, 0.7), C, 0.9, 11)

cam = bpy.data.cameras.new("cam"); cam.lens = 85; cam.sensor_width = 36; cam.sensor_fit = "VERTICAL"; cam.sensor_height = 36
co = bpy.data.objects.new("cam", cam); S.collection.objects.link(co); S.camera = co


def aim(view):
    from mathutils import Vector
    ang = {"front": 0, "q45": 45, "side": 90, "sideL": -90, "eye": 8, "mouth": 0, "face": 0}[view]
    dist, tgt = 0.92, Vector((0, 0.03, -0.022))
    cam.lens = 85
    if view == "eye": cam.lens, tgt = 330, Vector((0.012, -0.02, 0.002))
    if view == "face": cam.lens, tgt = 150, Vector((0, -0.02, -0.03))
    a = math.radians(ang)
    if view in ("q45", "side", "sideL"): tgt = Vector((0, {"q45": 0.05}.get(view, 0.075), -0.022))
    co.location = tgt + Vector((-math.sin(a) * dist, -math.cos(a) * dist, 0.0))
    co.rotation_euler = (tgt - co.location).to_track_quat("-Z", "Y").to_euler()


def match(c):
    """A measured camera: x_image = f * (R p + t) / z + (cx, cy), p in the head's own axes (Y up, +Z front), image y down."""
    from mathutils import Matrix, Vector
    R, t = np.array(c["R"]), np.array(c["t"]); M = np.array([[1, 0, 0], [0, 0, -1], [0, 1, 0]]); A = M @ np.stack([R[0], -R[1], -R[2]], 1); p = M @ (-R.T @ t); W = np.eye(4); W[:3, :3] = A; W[:3, 3] = p
    S.render.resolution_x, S.render.resolution_y = c["w"] * c.get("scale", 1), c["h"] * c.get("scale", 1); cam.sensor_fit = "HORIZONTAL"; cam.sensor_width = 36; cam.lens = c["f"] / c["w"] * 36; cam.clip_start = 0.01
    cam.shift_x, cam.shift_y = 0.5 - c["cx"] / c["w"], (c["cy"] - c["h"] / 2) / c["w"]; co.matrix_world = Matrix(W.tolist())


def rig(r):
    """Measuring light of a matched camera: grey world plus neutral area lights [azimuth, elevation, distance, size, watts], plain sRGB, transparent background. Fitted once, then the same for every head."""
    for o in [o for o in S.objects if o.type == "LIGHT" and not o.name.startswith("catch")]: bpy.data.objects.remove(o, do_unlink=True)
    w.node_tree.nodes["Background"].inputs[0].default_value = (1, 1, 1, 1); w.node_tree.nodes["Background"].inputs[1].default_value = r["world"]
    for i, (az, el, d, size, watts) in enumerate(r["lights"]): az, el = math.radians(az), math.radians(el); area("rig%d" % i, (C[0] - math.sin(az) * math.cos(el) * d, C[1] - math.cos(az) * math.cos(el) * d, C[2] + math.sin(el) * d), C, size, watts)
    S.view_settings.view_transform = "Standard"; S.view_settings.look = "None"; S.view_settings.exposure = 0; S.render.film_transparent = True; S.render.image_settings.color_mode = "RGBA"
    if O.get("exr"): S.render.image_settings.file_format = "OPEN_EXR"; S.render.image_settings.color_depth = "16"


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shading, shading2, shading3  # noqa: E402  (same folder)

for name in NAMES:
    z = np.load(os.path.join(WORK, name + ".npz"))
    if O.get("gaze") == "camera": mc = json.load(open(O["views"][0][4:])); O["gaze_at"] = (-np.array(mc["R"]).T @ np.array(mc["t"])).tolist()  # both eyes look into the matched camera
    objs = (shading3 if "a_thin" in z.files and O["mode"] == "skin" else shading2 if "fuzz" in z.files and O["mode"] == "skin" else shading).build(name, z, O, mesh, mat, S)
    if "look" in z.files and json.loads(str(z["look"])).get("rim_split") and O.get("light") == "three":  # lights from behind graze the pores: thousands of facets sparkle at any sample count; the skin takes only their diffuse part, the hair keeps the shine
        hair, rest = bpy.data.collections.new("hair"), bpy.data.collections.new("rest")
        for o in objs: (hair if o.name.startswith("groom") else rest).objects.link(o)
        for k in ("rim", "rim2"):
            a = bpy.data.objects[k]; q = bpy.data.objects.new(k + "_hair", a.data.copy()); q.matrix_world = a.matrix_basis.copy(); q.data.energy *= json.loads(str(z["look"]))["rim_split"]; S.collection.objects.link(q); q.light_linking.receiver_collection = hair; a.light_linking.receiver_collection = rest; a.visible_glossy = False
    lk = json.loads(str(z["look"])) if "look" in z.files else {}
    if lk.get("catch") and O.get("catch", 1) and O["mode"] == "skin":  # eye light: only the corneas see it, a round window above and beside the camera
        q = lk["catch"]; only = bpy.data.collections.new("cornea"); a, e = math.radians(q[0]), math.radians(q[1]); area("catch", (-math.sin(a) * math.cos(e) * q[2], -math.cos(a) * math.cos(e) * q[2], 0.02 + math.sin(e) * q[2]), (0, 0, 0), q[3], q[4], (1, 0.98, 0.95)); bpy.data.objects["catch"].light_linking.receiver_collection = only
        for o in objs:
            if o.name.startswith("cornea"): only.objects.link(o)
    for view in O["views"]:
        if view.startswith("cam:"): mc = json.load(open(view[4:])); match(mc); "rig" in mc and rig(mc["rig"]); view = os.path.basename(view[4:]).split(".")[0]
        else: aim(view)
        S.render.filepath = os.path.join(OUT, "%s_%s%s.%s" % (name, view, O["tag"], "exr" if O.get("exr") else "png"))
        bpy.ops.render.render(write_still=True)
    for o in objs + [o for o in S.objects if o.name.startswith("catch")]: bpy.data.objects.remove(o, do_unlink=True)
