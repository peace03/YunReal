"""Melts the separate locks and a layer over the scalp into the single closed shell AnyHair expects.
blender -b --factory-startup --disable-autoexec --python-exit-code 1 -P hair_fuse.py -- <work> <head> <volume> <out> [voxel mm]"""
import sys
import bpy
import numpy as np

A = sys.argv[sys.argv.index("--") + 1:]; WORK, HEAD, VOL, OUT = A[:4]; vox = float(A[4]) if len(A) > 4 else 1.1
z = np.load(WORK + "/" + HEAD + ".npz"); s = np.load(WORK + "/" + VOL + ".npz"); v, f = z["v"], z["f"]


def add(name, v, f):
    me = bpy.data.meshes.new(name); me.from_pydata((v * 1000).tolist(), [], [[i for i in q if i >= 0] for q in f.tolist()]); o = bpy.data.objects.new(name, me); bpy.context.collection.objects.link(o); return o


phi = np.degrees(np.arctan2(np.abs(v[:, 0]), v[:, 2] + 0.07)); hl = np.interp(phi, [0, 18, 32, 44, 54, 62, 70, 80, 105, 118, 135, 180], [0.070, 0.069, 0.063, 0.050, 0.032, 0.010, 0.013, 0.030, 0.026, -0.026, -0.058, -0.060])
on = (v[:, 1] > hl) & ~((np.abs(v[:, 0]) > 0.0705) & (v[:, 1] < 0.03) & (v[:, 2] > -0.09)); q = f[on[f[:, :3]].all(1) & (on[f[:, 3]] | (f[:, 3] < 0))]; used = np.unique(q[q >= 0]); m = np.full(len(v) + 1, -1); m[used] = np.arange(len(used))
cap = add("cap", v[used], m[q]); mo = cap.modifiers.new("t", "SOLIDIFY"); mo.thickness = 4.5; mo.offset = 1.0
vol = add("vol", s["v"], s["f"]); bpy.ops.object.select_all(action="DESELECT")
bpy.context.view_layer.objects.active = cap; cap.select_set(True); bpy.ops.object.modifier_apply(modifier="t"); vol.select_set(True); bpy.ops.object.join()
r = cap.modifiers.new("r", "REMESH"); r.mode = "VOXEL"; r.voxel_size = vox; bpy.ops.object.modifier_apply(modifier="r"); sm = cap.modifiers.new("s", "SMOOTH"); sm.factor = 0.5; sm.iterations = 3; bpy.ops.object.modifier_apply(modifier="s")
me = cap.data; me.calc_loop_triangles(); V = np.empty(len(me.vertices) * 3, "f4"); me.vertices.foreach_get("co", V); F = np.empty(len(me.loop_triangles) * 3, "i4"); me.loop_triangles.foreach_get("vertices", F); V = V.reshape(-1, 3) / 1000; F = F.reshape(-1, 3)
np.savez(WORK + "/" + OUT + ".npz", v=V, f=np.c_[F, np.full(len(F), -1)]); print(OUT, "fused triangles", len(F))
