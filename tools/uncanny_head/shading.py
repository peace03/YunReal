"""Node builder, tubes, strands and the clay look."""
import bpy
import numpy as np


def uv_ball(c, r, n=128, m=72, tmax=np.pi):
    t = np.linspace(0, tmax, m); p = np.linspace(0, 2 * np.pi, n, endpoint=False)
    T, P = np.meshgrid(t, p, indexing="ij")
    d = np.stack([np.sin(T) * np.cos(P), np.sin(T) * np.sin(P), np.cos(T)], -1); v = d * r + np.asarray(c)
    i = np.arange((m - 1) * n).reshape(m - 1, n); j = np.roll(i, -1, 1)
    return v.reshape(-1, 3), np.stack([i, i + n, j + n, j], -1).reshape(-1, 4), np.degrees(T).ravel(), P.ravel()


class G:
    """Tiny node builder."""
    def __init__(s, name):
        s.m = bpy.data.materials.new(name); s.m.use_nodes = True; s.t = s.m.node_tree; s.b = s.t.nodes["Principled BSDF"]; s.out = s.t.nodes["Material Output"]

    def n(s, kind, props=None, **kw):
        x = s.t.nodes.new(kind)
        for k, v in (props or {}).items(): setattr(x, k, v)
        for k, v in kw.items(): s.set(x.inputs[int(k[1:]) if k[0] == "i" and k[1:].isdigit() else k.replace("_", " ")], v)
        return x

    def set(s, sock, v):
        if isinstance(v, bpy.types.NodeSocket): s.t.links.new(v, sock)
        else: sock.default_value = (*v, 1) if isinstance(v, tuple) and len(v) == 3 and sock.type == "RGBA" else v

    def attr(s, name): return s.n("ShaderNodeAttribute", {"attribute_name": name}).outputs["Fac"]
    def math(s, op, a, b=0.0, c=None):
        x = s.n("ShaderNodeMath", {"operation": op}); s.set(x.inputs[0], a); s.set(x.inputs[1], b)
        if c is not None: s.set(x.inputs[2], c)
        return x.outputs[0]
    def mix(s, f, a, b, mode="MIX"):
        x = s.n("ShaderNodeMix", {"data_type": "RGBA", "blend_type": mode}); s.set(x.inputs[0], f); s.set(x.inputs[6], a); s.set(x.inputs[7], b); return x.outputs[2]
    def rng(s, x, a, b, c=0.0, d=1.0):
        y = s.n("ShaderNodeMapRange", {"interpolation_type": "SMOOTHSTEP"}); [s.set(y.inputs[i], q) for i, q in enumerate((x, a, b, c, d))]; return y.outputs[0]
    def noise(s, co, scale, detail=3.0, rough=0.5): return s.n("ShaderNodeTexNoise", Vector=co, Scale=scale, Detail=detail, Roughness=rough).outputs[0]


def strands(name, p, r, material, S, dull=None):
    c = bpy.data.hair_curves.new(name); n, k, _ = p.shape; c.add_curves([k] * n)
    q = np.stack([p[..., 0], -p[..., 2], p[..., 1]], -1).reshape(-1, 3).astype("f4")
    c.attributes["position"].data.foreach_set("vector", q.ravel())
    a = c.attributes.get("radius") or c.attributes.new("radius", "FLOAT", "POINT"); a.data.foreach_set("value", r.astype("f4").ravel())
    if dull is not None: c.attributes.new("dull", "FLOAT", "POINT").data.foreach_set("value", dull.astype("f4").ravel())
    c.materials.append(material); o = bpy.data.objects.new(name, c); S.collection.objects.link(o); return o


def tube(p, rad, k=8):
    d = np.gradient(p, axis=0); d /= np.linalg.norm(d, axis=1)[:, None]; u = np.cross(d, [0, 0, 1.0]); u /= np.linalg.norm(u, axis=1)[:, None]; w = np.cross(d, u)
    a = np.linspace(0, 2 * np.pi, k, endpoint=False); v = p[:, None] + rad[:, None, None] * (np.cos(a)[None, :, None] * u[:, None] + np.sin(a)[None, :, None] * w[:, None])
    i = np.arange((len(p) - 1) * k).reshape(-1, k); j = np.roll(i, -1, 1); return v.reshape(-1, 3), np.stack([i, i + k, j + k, j], -1).reshape(-1, 4)


def build(name, z, O, mesh, mat, S):
    """Clay, with "wire" the mesh lines; faces marked by mesh_check.py (a_bad) in red."""
    clay = mat("clay", Base_Color=(0.55, 0.5, 0.47, 1), Roughness=0.45)
    if O.get("wire"):
        t = clay.node_tree; w, x, y, r = (t.nodes.new(k) for k in ("ShaderNodeWireframe", "ShaderNodeMix", "ShaderNodeMix", "ShaderNodeAttribute")); w.use_pixel_size = True; w.inputs[0].default_value = O["wire"]; r.attribute_name = "bad"
        for q, c in ((y, (0.9, 0.03, 0.02, 1)), (x, (0.06, 0.07, 0.09, 1))): q.data_type = "RGBA"; q.inputs[7].default_value = c
        y.inputs[6].default_value = (0.55, 0.5, 0.47, 1); t.links.new(r.outputs["Fac"], y.inputs[0]); t.links.new(y.outputs[2], x.inputs[6]); t.links.new(w.outputs[0], x.inputs[0]); t.links.new(x.outputs[2], t.nodes["Principled BSDF"].inputs["Base Color"])
    white = mat("tooth", Base_Color=(0.72, 0.68, 0.6, 1), Roughness=0.2); gum = mat("gum", Base_Color=(0.42, 0.12, 0.11, 1), Roughness=0.3)
    objs = [mesh(name, z["v"], z["f"], clay, attrs={k[2:]: z[k] for k in z.files if k.startswith("a_")})]
    for e in z["eye"]:
        v, f, a, _ = uv_ball(e[:3], e[3]); ir = np.radians(24.8 / (e[3] / 0.015)); m = a < np.degrees(ir); v[m, 2] = e[2] + e[3] * np.cos(ir) - 0.0002 + 0.0006 * (a[m] / np.degrees(ir)) ** 2; objs.append(mesh("ball", v, f, white))  # flat iris
    return objs + [mesh(k, z["p_%s_v" % k], z["p_%s_f" % k], m) for k, m in (("teeth", white), ("gums", gum), ("tongue", gum))]
