"""Second skin, eye and hair look. Procedural only, as shading.py, whose node builder and helpers it shares."""
import json

import bpy
import numpy as np
from shading import G, eyeball, film, hair_mat, strands, tube, uv_ball


def skin(O):
    g = G("skin2"); b = g.b; m = g.math
    co0 = g.n("ShaderNodeTexCoord").outputs["Object"]
    lip, lid, inner, blood, sallow, under, shine, pores, lines, wet, slit = (g.attr(k) for k in ("lip", "lid", "inner", "blood", "sallow", "under", "shine", "pores", "lines", "wet", "slit"))
    warp = g.n("ShaderNodeTexNoise", Vector=co0, Scale=420.0, Detail=2.0); off = g.n("ShaderNodeVectorMath", {"operation": "SUBTRACT"}); g.set(off.inputs[0], warp.outputs["Color"]); off.inputs[1].default_value = (0.5, 0.5, 0.5)
    sc = g.n("ShaderNodeVectorMath", {"operation": "SCALE"}); g.set(sc.inputs[0], off.outputs[0]); sc.inputs["Scale"].default_value = 0.0011
    ad = g.n("ShaderNodeVectorMath", {"operation": "ADD"}); g.set(ad.inputs[0], co0); g.set(ad.inputs[1], sc.outputs[0]); co = ad.outputs[0]
    n8, n20, n3, n1 = g.noise(co0, 120, 3, 0.55), g.noise(co0, 48, 3, 0.55), g.noise(co0, 330, 3, 0.6), g.noise(co0, 1100, 3, 0.65)

    def pits(scale, lo, hi):  # round pits of uneven size, a share of the cells has none
        t = g.n("ShaderNodeTexVoronoi", {"feature": "F1"}, Vector=co, Scale=scale); s = g.n("ShaderNodeSeparateColor"); g.set(s.inputs[0], t.outputs["Color"])
        return m("MULTIPLY", g.rng(t.outputs["Distance"], hi, lo), g.rng(s.outputs[0], 0.25, 0.95))
    p1, p2 = pits(1000.0, 0.02, 0.36), pits(1750.0, 0.02, 0.40)
    cells = lambda scale: g.rng(g.n("ShaderNodeTexVoronoi", {"feature": "DISTANCE_TO_EDGE"}, Vector=co, Scale=scale).outputs[0], 0.0, 0.16)
    f1, f2 = cells(1500.0), cells(2900.0)
    # ---- colour: melanin and blood vary on their own scales
    base = g.mix(g.rng(n20, 0.34, 0.66), O.get("tone_a", (0.675, 0.425, 0.306)), O.get("tone_b", (0.745, 0.500, 0.375)))
    base = g.mix(m("MULTIPLY", g.rng(n8, 0.48, 0.70), O.get("mottle", 0.30)), base, (0.60, 0.345, 0.215))
    base = g.mix(m("MULTIPLY", sallow, O.get("sallow", 0.35)), base, (0.735, 0.500, 0.345))
    patch = g.rng(g.noise(co0, 210, 4, 0.7), 0.36, 0.68); red = m("MULTIPLY", blood, m("MULTIPLY_ADD", patch, 0.65, 0.35))
    base = g.mix(m("MULTIPLY", red, O.get("blood", 0.62)), base, (0.665, 0.250, 0.195))
    if O.get("peach"): base = g.mix(m("MULTIPLY", g.attr("peach"), m("MULTIPLY", m("MULTIPLY_ADD", patch, 0.25, 0.75), O["peach"])), base, (0.745, 0.335, 0.230))  # warm, soft, centred on the cheek
    base = g.mix(m("MULTIPLY", g.rng(n3, 0.52, 0.72), 0.20), base, (0.665, 0.300, 0.225))
    base = g.mix(m("MULTIPLY", lid, 0.40), base, (0.53, 0.275, 0.215)); base = g.mix(m("MULTIPLY", under, 0.20), base, (0.50, 0.275, 0.245))
    v = g.n("ShaderNodeTexVoronoi", {"feature": "F1"}, Vector=co, Scale=240.0); s = g.n("ShaderNodeSeparateColor"); g.set(s.inputs[0], v.outputs["Color"])
    spot = m("MULTIPLY", g.rng(v.outputs["Distance"], 0.20, 0.05), g.rng(s.outputs[1], 0.80, 0.97)); base = g.mix(m("MULTIPLY", spot, 0.36), base, (0.38, 0.185, 0.115))
    base = g.mix(m("MULTIPLY", m("MULTIPLY", m("MAXIMUM", p1, m("MULTIPLY", p2, 0.6)), pores), O.get("pore_col", 0.34)), base, (0.45, 0.225, 0.155))
    base = g.mix(m("MULTIPLY", m("SUBTRACT", 1.0, f1), 0.10), base, (0.50, 0.26, 0.19))
    lipc = g.mix(g.rng(n8, 0.35, 0.65), O.get("lip_a", (0.500, 0.175, 0.160)), O.get("lip_b", (0.590, 0.250, 0.220))); lipc = g.mix(m("MULTIPLY", g.rng(n3, 0.45, 0.7), 0.35), lipc, (0.44, 0.135, 0.13))
    edge = g.rng(m("ADD", lip, m("MULTIPLY_ADD", n3, 0.30, -0.15)), 0.05, 0.98); base = g.mix(m("MULTIPLY", edge, 0.84), base, lipc)
    base = g.mix(m("MULTIPLY", wet, 0.65), base, (0.60, 0.285, 0.245))
    ao = g.n("ShaderNodeAmbientOcclusion", {"samples": 8}, Distance=0.006).outputs["AO"]; cave = g.rng(ao, *O.get("cave", (0.22, 0.04)))
    dark = m("MAXIMUM", m("MAXIMUM", inner, cave), m("MULTIPLY", slit, 0.75)); base = g.mix(dark, base, (0.105, 0.026, 0.022))
    base = g.mix(m("MULTIPLY", g.attr("liner"), O.get("liner", 0.55)), base, O.get("liner_col", (0.10, 0.045, 0.035))); base = g.mix(m("MULTIPLY", g.attr("scalp"), O.get("scalp", 0.40)), base, O.get("scalp_col", (0.25, 0.170, 0.135)))
    g.set(b.inputs["Base Color"], base)
    # ---- shine: oily centre over dry sides, broken up by the relief
    ro = m("MULTIPLY_ADD", shine, -0.13, O.get("rough", 0.50)); ro = m("ADD", ro, m("MULTIPLY_ADD", n3, 0.36, -0.18)); ro = m("ADD", ro, m("MULTIPLY_ADD", n1, 0.22, -0.11)); ro = m("MULTIPLY_ADD", m("MULTIPLY", p1, pores), 0.12, ro)
    ro = m("MULTIPLY_ADD", edge, -0.10, ro); ro = m("MULTIPLY_ADD", wet, -0.25, ro); g.set(b.inputs["Roughness"], m("MAXIMUM", ro, 0.16)); g.set(b.inputs["IOR"], 1.42)
    g.set(b.inputs["Specular IOR Level"], m("MULTIPLY", m("MULTIPLY", 0.5, m("SUBTRACT", 1.0, dark)), m("MULTIPLY_ADD", g.attr("scalp"), -O.get("scalp_matte", 0.0), 1.0)))  # dark openings must not mirror the blue surroundings
    g.set(b.inputs["Coat Weight"], m("MULTIPLY", m("MULTIPLY", shine, m("SUBTRACT", 1.0, dark)), O.get("coat", 0.22))); b.inputs["Coat Roughness"].default_value = 0.27; b.inputs["Coat IOR"].default_value = 1.4
    b.subsurface_method = "RANDOM_WALK_SKIN"; b.inputs["Subsurface Weight"].default_value = 1.0; b.inputs["Subsurface Radius"].default_value = O.get("radius", (1.0, 0.40, 0.24)); b.inputs["Subsurface Anisotropy"].default_value = 0.7
    thin = m("MULTIPLY", m("MULTIPLY_ADD", lid, -0.6, 1.0), m("MULTIPLY_ADD", dark, -0.9, 1.0)); g.set(b.inputs["Subsurface Scale"], m("MULTIPLY", thin, O.get("sss", 0.0012)))
    # ---- relief in mm
    h = m("MULTIPLY", m("MULTIPLY", p1, pores), -O.get("pore_mm", 0.13)); h = m("MULTIPLY_ADD", m("MULTIPLY", p2, pores), -O.get("pore2_mm", 0.07), h)
    h = m("MULTIPLY_ADD", f1, O.get("cell_mm", 0.034), h); h = m("MULTIPLY_ADD", f2, O.get("cell2_mm", 0.018), h); h = m("MULTIPLY_ADD", n3, O.get("mid_mm", 0.16), h); h = m("MULTIPLY_ADD", n8, 0.22, h); h = m("MULTIPLY_ADD", n1, 0.035, h)
    mp = g.n("ShaderNodeMapping"); mp.inputs["Scale"].default_value = (0.16, 0.16, 1.0); g.set(mp.inputs["Vector"], co); cross = g.rng(g.noise(mp.outputs[0], 900, 3, 0.55), 0.40, 0.56); h = m("MULTIPLY_ADD", m("MULTIPLY", cross, lines), 0.055, h)
    h = m("MULTIPLY", h, m("SUBTRACT", 1.0, edge)); ml = g.n("ShaderNodeMapping"); ml.inputs["Scale"].default_value = (1.0, 0.22, 0.14); g.set(ml.inputs["Vector"], co0)
    crease = g.rng(g.noise(ml.outputs[0], 800, 3, 0.6), 0.36, 0.52); h = m("MULTIPLY_ADD", m("MULTIPLY", crease, edge), O.get("lip_line_mm", 0.10), h); h = m("MULTIPLY_ADD", m("MULTIPLY", n3, edge), 0.12, h)
    g.set(b.inputs["Normal"], g.n("ShaderNodeBump", Height=h, Strength=O.get("bump", 1.0), Distance=0.001).outputs[0])
    return g.m


def skin_maps(d, tiles):
    """The same skin from baked GNM UV maps plus a tiling micro normal: what a real-time material would get."""
    g = G("skin_maps"); b, m = g.b, g.math; co = g.n("ShaderNodeTexCoord").outputs["UV"]; ld = lambda n, c="Non-Color": (lambda i: (setattr(i.colorspace_settings, "name", c), i)[1])(bpy.data.images.load(d + "/" + n))
    tex = lambda i, v: g.n("ShaderNodeTexImage", {"image": i}, Vector=v).outputs["Color"]; sp = lambda c: (lambda x: (g.set(x.inputs[0], c), x.outputs)[1])(g.n("ShaderNodeSeparateColor"))
    g.set(b.inputs["Base Color"], tex(ld("skin_albedo.png", "sRGB"), co)); q = sp(tex(ld("skin_rsc.png"), co)); g.set(b.inputs["Roughness"], q[0]); g.set(b.inputs["Specular IOR Level"], q[1]); g.set(b.inputs["Coat Weight"], q[2]); b.inputs["Coat Roughness"].default_value = 0.27; b.inputs["IOR"].default_value = 1.42
    mp = g.n("ShaderNodeMapping", Vector=co); mp.inputs["Scale"].default_value = (tiles, tiles, 1); add = lambda a, c: (lambda x: (g.set(x.inputs[0], a), g.set(x.inputs[1], c), x.outputs[0])[2])(g.n("ShaderNodeVectorMath", {"operation": "ADD"}))
    nm = add(add(tex(ld("skin_normal.png"), co), tex(ld("skin_micro_normal.png"), mp.outputs[0])), (-0.5, -0.5, -1.0)); g.set(b.inputs["Normal"], g.n("ShaderNodeNormalMap", Color=nm).outputs[0])
    b.subsurface_method = "RANDOM_WALK_SKIN"; b.inputs["Subsurface Weight"].default_value = 1; b.inputs["Subsurface Radius"].default_value = (1.0, 0.40, 0.24); b.inputs["Subsurface Anisotropy"].default_value = 0.7; g.set(b.inputs["Subsurface Scale"], m("MULTIPLY", g.rng(q[1], 0.0, 0.5), 0.0012)); return g.m


def cards(img):
    g = G("lash_cards"); t = g.n("ShaderNodeTexImage", {"image": bpy.data.images.load(img)}); g.set(g.b.inputs["Base Color"], (0.006, 0.004, 0.0035)); g.b.inputs["Roughness"].default_value = 0.45; g.set(g.b.inputs["Alpha"], t.outputs["Alpha"]); return g.m


def flesh():
    g = G("caruncle"); b = g.b; b.inputs["Base Color"].default_value = (0.56, 0.27, 0.225, 1); b.inputs["Roughness"].default_value = 0.22; return g.m  # no SSS: red leaks out of parts this small and leaves them blue


def build(name, z, O, mesh, mat, S):
    if "look" in z.files: O = {**{k: tuple(q) if isinstance(q, list) else q for k, q in json.loads(str(z["look"])).items()}, **O}
    at = {k[2:]: z[k] for k in z.files if k.startswith("a_")}; mp, base = O.get("maps"), O.get("base", "").replace("\\", "/"); uvs = np.load(base + "_uv.npz") if mp else None
    objs = [mesh(name, z["v"], z["f"], skin_maps(mp, float(uvs["mm"]) / 12.0) if mp else skin(O), attrs={} if mp else at)]
    if mp: objs[0].data.uv_layers.new(name="uv").data.foreach_set("uv", uvs["uv"].reshape(-1))
    iris = O.get("iris_deg", 24.8)
    for i, e in enumerate(z["eye"]):
        k = e[3] / 0.015; v, f, a, p = uv_ball(e[:3], e[3]); ir = np.radians(iris / k); q = a < np.degrees(ir); v[q, 2] = e[2] + e[3] * np.cos(ir) - 0.0002 + 0.0006 * (a[q] / np.degrees(ir)) ** 2
        objs.append(mesh("ball", v, f, eyeball({"sclera_a": (0.53, 0.450, 0.405), "sclera_b": (0.52, 0.29, 0.25), "sclera_deg": 58, "iris_dark": 0.45, **O}), attrs={"ang": a * k, "phi": p})); v, f, a, _ = uv_ball(e[:3], e[3] + 0.00008, bulge=0.03, tmax=1.7); objs.append(mesh("cornea", v, f, film()))
        m = z["margin%d" % i]; c = m[np.argmin(np.abs(m[:, 0]))]; s = np.sign(e[0]); k0 = z["lm"][42 if s > 0 else 39]; v, f, _, _ = uv_ball((0, 0, 0), 1.0, 32, 18)
        objs.append(mesh("caruncle", v * [0.0024, 0.0016, 0.0022] + [0.5 * (c[0] + k0[0]) + s * 0.0003, 0.5 * (c[1] + k0[1]) + 0.0002, k0[2] - 0.0036], f, flesh()))
        p = m[::4]; t = np.linspace(0, 1, len(p)); v, f = tube(p + [0, -0.00012, 0.0], 0.00036 * np.sin(np.pi * np.clip(t, 0.05, 0.95)) ** 0.4); objs.append(mesh("waterline", v, f, flesh()))
    for k, c in (("teeth", (0.60, 0.55, 0.47, 1)), ("gums", (0.40, 0.12, 0.11, 1)), ("tongue", (0.40, 0.12, 0.11, 1))): objs.append(mesh(k, z["p_%s_v" % k], z["p_%s_f" % k], mat(k, Base_Color=c, Roughness=0.3)))
    n = int(z["n_lash"])
    if O.get("cards"):
        c = np.load(base + "_cards.npz"); o = mesh("lash_cards", c["v"], c["f"], cards(O["cards"])); o.data.uv_layers.new(name="uv").data.foreach_set("uv", c["uv"][c["f"]].astype("f4").reshape(-1)); objs.append(o)
    else: objs.append(strands("lash", z["hair"][:n], z["hair_r"][:n], hair_mat("lash", (0.0018, 0.0012, 0.001)), S))
    objs.append(strands("brow", z["hair"][n:], z["hair_r"][n:], hair_mat("brow", (0.030, 0.019, 0.013), 0.4), S))
    if O.get("fuzz", 1): objs.append(strands("fuzz", z["fuzz"], z["fuzz_r"], hair_mat("fuzz", (0.40, 0.27, 0.19), 0.5), S))
    if "groom" in z.files: objs.append(strands("groom", z["groom"], z["groom_r"], hair_mat("groom", O.get("hair_color", (0.0125, 0.0070, 0.0048)), O.get("hair_rough", 0.27), O.get("hair_ior", 1.55), O.get("root_ior")), S, z["groom_dull"] if "groom_dull" in z.files else None))
    if O.get("glint"):  # the light mirrored in the eye is not cut up by lashes and hair
        for o in objs:
            if o.type == "CURVES": o.visible_glossy = False
    return objs
