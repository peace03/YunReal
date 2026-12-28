"""Bakes the procedural skin into GNM UV maps: albedo, tangent normal, roughness / specular / coat, zone masks. No light is involved.
blender -b --factory-startup --disable-autoexec --python-exit-code 1 -P bake.py -- <work> <head> <map dir> <px>"""
import os, sys
import bpy
import numpy as np

W, H, OUT, PX = sys.argv[sys.argv.index("--") + 1:][:4]; PX = int(PX); sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shading2  # noqa: E402
bpy.ops.wm.read_factory_settings(use_empty=True); S = bpy.context.scene; S.render.engine = "CYCLES"; p = bpy.context.preferences.addons["cycles"].preferences; p.compute_device_type = "OPTIX"; p.get_devices()
for d in p.devices: d.use = d.type == "OPTIX"
S.cycles.device = "GPU"; S.cycles.samples = 16; S.cycles.use_denoising = False; S.view_settings.view_transform = "Standard"
z = np.load(W + "/" + H + ".npz"); uv = np.load(W + "/" + H + "_uv.npz")["uv"]; v = z["v"]
me = bpy.data.meshes.new("head"); me.from_pydata(np.c_[v[:, 0], -v[:, 2], v[:, 1]].tolist(), [], z["f"].tolist()); me.shade_smooth()
for k in z.files:
    if k.startswith("a_"): me.attributes.new(k[2:], "FLOAT", "POINT").data.foreach_set("value", z[k].astype("f4"))
me.uv_layers.new(name="uv").data.foreach_set("uv", uv.reshape(-1)); m = shading2.skin({}); me.materials.append(m); o = bpy.data.objects.new("head", me); S.collection.objects.link(o); bpy.context.view_layer.objects.active = o; o.select_set(True)
t = m.node_tree; b = t.nodes["Principled BSDF"]; out = t.nodes["Material Output"]; em = t.nodes.new("ShaderNodeEmission"); im = t.nodes.new("ShaderNodeTexImage"); t.nodes.active = im
src = lambda k: b.inputs[k].links[0].from_socket


def rgb(*s):
    c = t.nodes.new("ShaderNodeCombineColor")
    for i, q in enumerate(s): t.links.new(q, c.inputs[i])
    return c.outputs[0]


at = lambda k: next(n for n in t.nodes if n.bl_idname == "ShaderNodeAttribute" and n.attribute_name == k).outputs["Fac"]
S.render.bake.margin = 24; S.render.image_settings.file_format = "PNG"
for name, sock, srgb in (("albedo", src("Base Color"), True), ("rsc", rgb(src("Roughness"), src("Specular IOR Level"), src("Coat Weight")), False), ("zones", rgb(at("blood"), at("shine"), at("pores")), False), ("normal", None, False)):
    i = bpy.data.images.new(name, PX, PX, float_buffer=False); i.colorspace_settings.name = "sRGB" if srgb else "Non-Color"; im.image = i
    if sock: t.links.new(sock, em.inputs[0]); t.links.new(em.outputs[0], out.inputs[0]); bpy.ops.object.bake(type="EMIT")
    else: t.links.new(b.outputs[0], out.inputs[0]); bpy.ops.object.bake(type="NORMAL", normal_space="TANGENT")
    i.filepath_raw = OUT + "/skin_%s.png" % name; i.file_format = "PNG"; i.save(); print("baked", name)
