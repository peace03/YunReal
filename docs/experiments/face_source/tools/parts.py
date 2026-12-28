"""Head as separate parts (skin, iris, sclera, cornea, tear film and rim, lid margin, caruncle, teeth, gums, tongue, lash cards) in one GLB.
blender -b --factory-startup --disable-autoexec --python-exit-code 1 -P parts.py -- <work> <head> <map dir> <out.glb>"""
import os, sys
import addon_utils
import bpy
import numpy as np

W, H, MAPS, OUT = sys.argv[sys.argv.index("--") + 1:][:4]; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from shading import tube, uv_ball  # noqa: E402
bpy.ops.wm.read_factory_settings(use_empty=True); addon_utils.enable("io_scene_gltf2"); S = bpy.context.scene; z = np.load(W + "/" + H + ".npz"); stats = []


def part(name, v, f, color, rough, alpha=1.0, uv=None, img=None):
    v, f = np.asarray(v, "f8"), np.asarray(f); used = np.unique(f[f >= 0]); m = np.zeros(len(v), int); m[used] = np.arange(len(used)); g = [[int(m[i]) for i in q if i >= 0] for q in f]; v = v[used]
    me = bpy.data.meshes.new(name); me.from_pydata(np.c_[v[:, 0], -v[:, 2], v[:, 1]].tolist(), [], g); me.shade_smooth(); t = bpy.data.materials.new(name); t.use_nodes = True; b = t.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*color, 1); b.inputs["Roughness"].default_value = rough; b.inputs["Alpha"].default_value = alpha
    if uv is not None: me.uv_layers.new(name="uv").data.foreach_set("uv", np.asarray(uv, "f4").reshape(-1))
    if img: x = t.node_tree.nodes.new("ShaderNodeTexImage"); x.image = bpy.data.images.load(img); t.node_tree.links.new(x.outputs["Color"], b.inputs["Base Color"]); t.node_tree.links.new(x.outputs["Alpha"], b.inputs["Alpha"])
    me.materials.append(t); S.collection.objects.link(bpy.data.objects.new(name, me)); stats.append((name, sum(len(q) - 2 for q in g)))


part("skin", z["v"], z["f"], (0.72, 0.47, 0.35), 0.5, uv=np.load(W + "/" + H + "_uv.npz")["uv"])
for i, e in enumerate(z["eye"]):
    s = "L" if e[0] > 0 else "R"; k = e[3] / 0.015; deg = 24.8 / k; v, f, a, _ = uv_ball(e[:3], e[3], 64, 48); ir = np.radians(deg); q = a < deg; v[q, 2] = e[2] + e[3] * np.cos(ir) - 0.0002 + 0.0006 * (a[q] / deg) ** 2; inner = a[f].max(1) <= deg + 2
    part("iris_" + s, v, f[inner], (0.05, 0.025, 0.013), 0.35); part("sclera_" + s, v, f[~inner], (0.53, 0.45, 0.405), 0.35)
    v, f, a, _ = uv_ball(e[:3], e[3] + 0.00008, 64, 48, bulge=0.03, tmax=1.7); c = a[f].max(1) <= 34; part("cornea_" + s, v, f[c], (1, 1, 1), 0.02, 0.05); part("tearfilm_" + s, v, f[~c], (1, 1, 1), 0.02, 0.05)
    p = z["margin%d" % i][::4]; t = np.linspace(0, 1, len(p)); w = np.sin(np.pi * np.clip(t, 0.05, 0.95)) ** 0.4; v, f = tube(p + [0, -0.00012, 0], 0.00036 * w); part("lidmargin_" + s, v, f, (0.56, 0.27, 0.225), 0.22); v, f = tube(p + [0, 0.0002, 0.0002], 0.00010 * w); part("tearline_" + s, v, f, (1, 1, 1), 0.05, 0.15)
    c, k0, g = z["margin%d" % i], z["lm"][42 if e[0] > 0 else 39], np.sign(e[0]); c = c[np.argmin(np.abs(c[:, 0]))]; v, f, _, _ = uv_ball((0, 0, 0), 1.0, 24, 14); part("caruncle_" + s, v * [0.0024, 0.0016, 0.0022] + [0.5 * (c[0] + k0[0]) + g * 0.0003, 0.5 * (c[1] + k0[1]) + 0.0002, k0[2] - 0.0036], f, (0.56, 0.27, 0.225), 0.22)
for k, c in (("teeth", (0.6, 0.55, 0.47)), ("gums", (0.4, 0.12, 0.11)), ("tongue", (0.4, 0.12, 0.11))): part(k, z["p_%s_v" % k], z["p_%s_f" % k], c, 0.3)
c = np.load(W + "/" + H + "_cards.npz"); part("lash_cards", c["v"], c["f"], (0.01, 0.01, 0.01), 0.4, uv=c["uv"][c["f"]], img=MAPS + "/lash_cards.png")
bpy.ops.export_scene.gltf(filepath=OUT, export_format="GLB", export_yup=True); print("parts", stats, os.path.getsize(OUT))
# read it back: every part must survive the export
bpy.ops.wm.read_factory_settings(use_empty=True); addon_utils.enable("io_scene_gltf2"); bpy.ops.import_scene.gltf(filepath=OUT); got = {o.name for o in bpy.data.objects if o.type == "MESH"}; assert got == {n for n, _ in stats}, got ^ {n for n, _ in stats}; print("read back", len(got), "parts")
