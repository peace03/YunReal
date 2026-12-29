"""Clay and procedural skin / eye / strand looks. Every map is a node pattern; no image texture is used."""
import bpy
import numpy as np

TUCK = 0.1

def uv_ball(c, r, n=128, m=72, bulge=0.0, tmax=np.pi, fit=None):
    t = np.linspace(0, tmax, m); p = np.linspace(0, 2 * np.pi, n, endpoint=False)
    T, P = np.meshgrid(t, p, indexing="ij"); rr = r * (1 + bulge * np.exp(-(T / 0.38) ** 4))
    d = np.stack([np.sin(T) * np.cos(P), np.sin(T) * np.sin(P), np.cos(T)], -1); v = d * rr[..., None] + np.asarray(c)
    if fit is not None:  # the engine draws its ball back under the lids (animation::make_eye_mesh, tuck)
        hw = fit[3]; x = v[..., 0] - fit[0]; dx = np.clip(x, -hw, hw)
        past = np.maximum.reduce([np.abs(x) - hw, v[..., 1] - (fit[4] + fit[5] * dx + fit[6] * dx ** 2), fit[7] + fit[8] * dx + fit[9] * dx ** 2 - v[..., 1], 0 * x])
        k = np.clip((past / hw - 0.07) / 0.2, 0, 1); v = d * (rr * (1 - TUCK * k * k * (3 - 2 * k)))[..., None] + np.asarray(c)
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


def skin(O):
    g = G("skin"); co = g.n("ShaderNodeTexCoord").outputs["Object"]; b = g.b
    lip, flush, oil, pore, lid, inner = (g.attr(k) for k in ("lip", "flush", "oil", "pore", "lid", "inner"))
    big, mid, fine = g.noise(co, 28, 4), g.noise(co, 140, 4, 0.6), g.noise(co, 900, 3, 0.6)
    base = g.mix(g.rng(big, 0.3, 0.7), O.get("skin_a", (0.70, 0.445, 0.325)), O.get("skin_b", (0.76, 0.51, 0.385)))
    base = g.mix(g.math("MULTIPLY", g.rng(mid, 0.42, 0.72), 0.30), base, (0.66, 0.36, 0.27))
    base = g.mix(g.math("MULTIPLY", flush, g.math("MULTIPLY_ADD", mid, 0.55, O.get("flush", 0.22))), base, (0.70, 0.27, 0.215))
    base = g.mix(g.math("MULTIPLY", lid, 0.42), base, (0.56, 0.285, 0.225))
    # sparse small freckles and pore darkening
    vor = g.n("ShaderNodeTexVoronoi", {"feature": "F1"}, Vector=co, Scale=210.0); spot = g.math("MULTIPLY", g.rng(vor.outputs[0], 0.17, 0.05), g.rng(g.noise(co, 95, 1), 0.62, 0.70))
    base = g.mix(g.math("MULTIPLY", spot, 0.35), base, (0.33, 0.155, 0.10))
    p1 = g.n("ShaderNodeTexVoronoi", {"feature": "F1"}, Vector=co, Scale=O.get("pore_scale", 1150.0)); hole = g.rng(p1.outputs[0], 0.34, 0.06)
    base = g.mix(g.math("MULTIPLY", g.math("MULTIPLY", hole, pore), 0.32), base, (0.42, 0.21, 0.15))
    lipc = g.mix(g.rng(big, 0.35, 0.65), O.get("lip_a", (0.50, 0.155, 0.145)), O.get("lip_b", (0.575, 0.205, 0.185)))
    base = g.mix(g.math("MULTIPLY", lip, 0.88), base, lipc); base = g.mix(inner, base, (0.10, 0.025, 0.02))
    base = g.mix(g.math("MULTIPLY", g.attr("liner"), 0.8), base, (0.06, 0.028, 0.022))
    base = g.mix(g.math("MULTIPLY", g.attr("scalp"), 0.55), base, (0.20, 0.125, 0.09))
    ao = g.n("ShaderNodeAmbientOcclusion", {"samples": 8}, Distance=0.012).outputs["AO"]; cave = g.rng(ao, 0.42, 0.12)  # nostrils, mouth, ear canal
    base = g.mix(cave, base, (0.09, 0.022, 0.016)); inner = g.math("MAXIMUM", inner, cave)
    g.set(b.inputs["Base Color"], base)
    rough = g.math("MULTIPLY_ADD", oil, -0.12, 0.46); rough = g.math("ADD", rough, g.math("MULTIPLY_ADD", fine, 0.16, -0.08)); rough = g.math("MULTIPLY_ADD", lip, -0.12, rough)
    g.set(b.inputs["Roughness"], rough); g.set(b.inputs["IOR"], 1.42)
    g.set(b.inputs["Subsurface Weight"], 1.0); b.inputs["Subsurface Radius"].default_value = (1.0, 0.42, 0.25); thin = g.math("MULTIPLY", g.math("MULTIPLY_ADD", lid, -0.75, 1.0), g.math("MULTIPLY_ADD", inner, -0.95, 1.0)); g.set(b.inputs["Subsurface Scale"], g.math("MULTIPLY", thin, O.get("sss", 0.0016)))
    # relief in metres: pores, fine cross lines, soft unevenness, lip lines
    lines = g.n("ShaderNodeTexVoronoi", {"feature": "DISTANCE_TO_EDGE"}, Vector=co, Scale=2300.0).outputs[0]
    h = g.math("MULTIPLY", g.math("MULTIPLY", hole, pore), -O.get("pore_mm", 0.07)); h = g.math("MULTIPLY_ADD", g.rng(lines, 0.0, 0.22), 0.017, h)
    h = g.math("MULTIPLY_ADD", mid, 0.075, h); h = g.math("MULTIPLY_ADD", fine, 0.02, h)
    mp = g.n("ShaderNodeMapping", Vector=co); mp.inputs["Scale"].default_value = (1.0, 0.25, 0.16)
    ll = g.noise(mp.outputs[0], 1500, 2, 0.6); g.set(mp.inputs["Vector"], co)
    keep = g.math("SUBTRACT", 1.0, lip); h = g.math("MULTIPLY", h, keep); h = g.math("MULTIPLY_ADD", g.math("MULTIPLY", ll, lip), 0.16, h)
    bu = g.n("ShaderNodeBump", Height=h, Strength=O.get("bump", 1.0), Distance=0.001)
    g.set(b.inputs["Normal"], bu.outputs[0])
    return g.m


def eyeball(O):
    g = G("eye"); a, ph = g.attr("ang"), g.attr("phi"); b = g.b; co = g.n("ShaderNodeTexCoord").outputs["Object"]
    iris = O.get("iris_deg", 24.8)
    comb = g.n("ShaderNodeCombineXYZ", X=g.math("MULTIPLY", g.math("SINE", ph), 5.0), Y=g.math("MULTIPLY", g.math("COSINE", ph), 5.0), Z=g.math("MULTIPLY", a, 0.05))
    fib = g.noise(comb.outputs[0], 5.0, 5, 0.65)
    c = g.mix(g.rng(a, 8, 20), (0.075, 0.035, 0.016), (0.034, 0.015, 0.0075)); c = g.mix(g.rng(fib, 0.38, 0.7), c, (0.13, 0.062, 0.028))
    c = g.mix(O.get("iris_dark", 0.0), c, (0.022, 0.012, 0.008))
    c = g.mix(g.rng(a, iris - 6, iris - 0.5), c, (0.010, 0.006, 0.005)); c = g.mix(g.rng(a, 8.8, 7.8), c, (0.002, 0.002, 0.002))
    veins = g.math("MULTIPLY", g.rng(g.math("ABSOLUTE", g.math("SUBTRACT", g.noise(co, 420, 4, 0.7), 0.5)), 0.018, 0.0), g.rng(a, 42, 75))
    s = g.mix(g.rng(a, 26, O.get("sclera_deg", 70)), O.get("sclera_a", (0.60, 0.57, 0.545)), O.get("sclera_b", (0.50, 0.33, 0.29))); s = g.mix(g.math("MULTIPLY", veins, 0.35), s, (0.5, 0.1, 0.08))
    g.set(b.inputs["Base Color"], g.mix(g.rng(a, iris - 1.2, iris + 1.6), c, s)); g.set(b.inputs["Roughness"], 0.35); g.set(b.inputs["Specular IOR Level"], 0.2)
    g.set(b.inputs["Subsurface Weight"], g.math("MULTIPLY", g.rng(a, iris, iris + 3), 0.5)); g.set(b.inputs["Subsurface Scale"], 0.001)
    return g.m


def film(name="film", rough=0.015):
    g = G(name); t = g.n("ShaderNodeBsdfTransparent"); r = g.n("ShaderNodeBsdfGlossy", Roughness=rough); fr = g.n("ShaderNodeFresnel", IOR=1.38); m = g.n("ShaderNodeMixShader")
    lp = g.n("ShaderNodeLightPath"); f = g.math("MULTIPLY", fr.outputs[0], g.math("SUBTRACT", 1.0, lp.outputs["Is Shadow Ray"]))
    g.set(m.inputs[0], f); g.set(m.inputs[1], t.outputs[0]); g.set(m.inputs[2], r.outputs[0]); g.t.links.new(m.outputs[0], g.out.inputs[0]); return g.m


def hair_mat(name, color, rough=0.32, ior=1.55, root_ior=None):
    g = G(name); h = g.n("ShaderNodeBsdfHairPrincipled", {"model": "CHIANG", "parametrization": "COLOR"}); h.inputs["Color"].default_value = (*color, 1)
    h.inputs["Roughness"].default_value = rough; h.inputs["IOR"].default_value = ior; root_ior and g.set(h.inputs["IOR"], g.math("MULTIPLY_ADD", g.attr("dull"), root_ior - ior, ior)); h.inputs["Radial Roughness"].default_value = 0.45; [setattr(i, "default_value", 0.15) for i in h.inputs if i.name in ("Random Color", "Random Roughness")]; g.t.links.new(h.outputs[0], g.out.inputs[0]); return g.m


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
    if not hasattr(S, "_"): pass
    S.cycles_curves.shape = "THICK" if hasattr(S.cycles_curves, "shape") else S.cycles_curves.shape
    look = O["mode"] == "skin"
    clay = skin(O) if look else mat("clay", Base_Color=(0.55, 0.5, 0.47, 1), Roughness=0.45)
    if not look and O.get("wire"):  # mesh lines, faces marked by mesh_check.py (a_bad) in red
        t = clay.node_tree; w, x, y, r = (t.nodes.new(k) for k in ("ShaderNodeWireframe", "ShaderNodeMix", "ShaderNodeMix", "ShaderNodeAttribute")); w.use_pixel_size = True; w.inputs[0].default_value = O["wire"]; r.attribute_name = "bad"
        for q, c in ((y, (0.9, 0.03, 0.02, 1)), (x, (0.06, 0.07, 0.09, 1))): q.data_type = "RGBA"; q.inputs[7].default_value = c
        y.inputs[6].default_value = (0.55, 0.5, 0.47, 1); t.links.new(r.outputs["Fac"], y.inputs[0]); t.links.new(y.outputs[2], x.inputs[6]); t.links.new(w.outputs[0], x.inputs[0]); t.links.new(x.outputs[2], t.nodes["Principled BSDF"].inputs["Base Color"])
    white = mat("tooth", Base_Color=(0.72, 0.68, 0.6, 1), Roughness=0.2); gum = mat("gum", Base_Color=(0.42, 0.12, 0.11, 1), Roughness=0.3)
    at = {k[2:]: z[k] for k in z.files if k.startswith("a_")}
    objs = [mesh(name, z["v"], z["f"], clay, attrs=at, sub=0 if len(z["v"]) > 40000 else 2)]
    for i, e in enumerate(z["eye"]):
        fit = z["fit"][i] if "fit" in z.files else None; k = e[3] / 0.015  # same iris size in mm on every ball
        v, f, a, p = uv_ball(e[:3], e[3], fit=fit)
        # flat iris a little behind the cornea
        ir = np.radians(O.get("iris_deg", 24.8) / k); m = a < np.degrees(ir); v[m, 2] = e[2] + e[3] * np.cos(ir) - 0.0002 + 0.0006 * (a[m] / np.degrees(ir)) ** 2
        objs.append(mesh("ball", v, f, eyeball(O) if look else white, attrs={"ang": a * k, "phi": p}))
        if look:
            v, f, a, _ = uv_ball(e[:3], e[3] + 0.00008, bulge=0.03 if fit is None else 0.0, tmax=1.7, fit=fit); objs.append(mesh("cornea", v, f, film()))
    for k, m in (("teeth", white), ("gums", gum), ("tongue", gum)):
        if "p_%s_v" % k in z: objs.append(mesh(k, z["p_%s_v" % k], z["p_%s_f" % k], m))
    if "hair" in z and look:
        n = int(z["n_lash"]); objs.append(strands("lash", z["hair"][:n], z["hair_r"][:n], hair_mat("lash", (0.0015, 0.001, 0.001)), S))
        objs.append(strands("brow", z["hair"][n:], z["hair_r"][n:], hair_mat("brow", O.get("brow_color", (0.016, 0.0115, 0.009))), S))
        for i in range(2):
            if "margin%d" % i in z:
                p = z["margin%d" % i][::4]; t = np.linspace(0, 1, len(p)); v, f = tube(p + [0, 0.0001, 0.0001], 0.00015 * np.sin(np.pi * np.clip(t, 0.04, 0.96)) ** 0.5); objs.append(mesh("tear", v, f, film("tear", 0.12)))
    if "groom" in z.files and look:
        objs.append(strands("groom", z["groom"], z["groom_r"], hair_mat("groom", O.get("hair_color", (0.021, 0.0115, 0.0075)), 0.28), S))
    return objs
