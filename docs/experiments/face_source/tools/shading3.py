"""Third look, on top of shading2: two specular lobes, roughness by zone, thickness driven light bleeding, velvet sheen, refracting cornea over
a sunken iris, tear line, lid shadow on the white of the eye, clear lip coat and pigment based hair with its own cross roughness."""
import json

import bpy
import numpy as np
from shading import G, strands, tube, uv_ball
from shading2 import flesh, skin as skin2


def skin(O):
    mt = skin2(O); t = mt.node_tree; g = G.__new__(G); g.m, g.t, g.b, g.out = mt, t, t.nodes["Principled BSDF"], t.nodes["Material Output"]; b, m = g.b, g.math
    src = lambda n: (b.inputs[n].links[0].from_socket if b.inputs[n].is_linked else b.inputs[n].default_value)
    lip, wet, lid, thin, shine, cheek, inner, scalp, cover = (g.attr(k) for k in ("lip", "wet", "lid", "thin", "shine", "peach", "inner", "scalp", "cover")); hid = m("MAXIMUM", scalp, g.rng(cover, 0.15, 0.7)); lipm = g.rng(lip, 0.15, 0.9)
    if O.get("photo"):  # colour ratio taken from the matched picture, light removed (project_tex.py)
        r = g.n("ShaderNodeAttribute", {"attribute_name": "photo"}).outputs["Color"]; g.set(b.inputs["Base Color"], g.mix(O["photo"], src("Base Color"), g.mix(1.0, src("Base Color"), g.mix(1.0, r, (2.0, 2.0, 2.0), "MULTIPLY"), "MULTIPLY")))
    g.set(b.inputs["Base Color"], g.mix(m("MULTIPLY", g.attr("socket"), O.get("socket", 0.30)), src("Base Color"), (0.590, 0.300, 0.215)))  # warmer, darker skin around the eyes
    if O.get("lip_in"): g.set(b.inputs["Base Color"], g.mix(m("MULTIPLY", m("MULTIPLY", lipm, g.attr("lipin")), O.get("lip_in_mix", 0.8)), src("Base Color"), O["lip_in"]))  # redder towards the inside, the rim fades into the skin
    if O.get("ear_ao"): ao = g.n("ShaderNodeAmbientOcclusion", {"samples": 8}, Distance=0.014).outputs["AO"]; g.set(b.inputs["Base Color"], g.mix(m("MULTIPLY", m("MULTIPLY", g.rng(ao, 0.80, 0.25), g.attr("earin")), O["ear_ao"]), src("Base Color"), (0.30, 0.105, 0.070)))  # deep parts of the ear, warmer and darker
    mk = O.get("makeup"); amt = lambda k: O.get("mk", 1.0) * mk.get(k, 0.0)
    if mk:  # layers from makeup.py: even base first, then colour, lines last
        for k, at, col in (("base", "base", (0.80, 0.535, 0.42)), ("blush", "blush", (0.80, 0.33, 0.25)), ("roll", "roll", (0.86, 0.60, 0.49)), ("groove", "groove", (0.50, 0.24, 0.17)), ("shadow", "shadow", (0.42, 0.20, 0.14)), ("lip", "lip", (0.62, 0.215, 0.185)), ("lip_edge", "lipedge", (0.76, 0.42, 0.34)), ("lip_in", "lipin", (0.42, 0.045, 0.05)), ("under", "under", (0.20, 0.085, 0.06)), ("liner", "liner", (0.010, 0.006, 0.005)), *([("brow", "brow", (0.30, 0.175, 0.115))] if mk.get("brow") else []), *[(k, k, c) for k, c in (("contour", (0.47, 0.265, 0.185)), ("ridge", (0.95, 0.70, 0.575)), ("tri", (0.50, 0.215, 0.155)), ("lipcorner", (0.27, 0.11, 0.085))) if mk.get(k)]):
            f = m("MULTIPLY", g.attr("mk_" + at), amt(k)); f = m("MULTIPLY", f, lipm) if k == "lip_in" else f; g.set(b.inputs["Base Color"], g.mix(f, src("Base Color"), tuple(mk.get(k + "_col", col))))
    if O.get("tone_var"):  # faint colour changes at two scales, warmer and paler by turns; too weak to read as patches
        co = g.n("ShaderNodeTexCoord").outputs["Object"]; sk = m("MULTIPLY", O["tone_var"], m("SUBTRACT", 1.0, lipm))
        for sc_, wa, pa in ((60, (0.985, 0.94, 0.91), (1.0, 1.0, 0.985)), (260, (0.975, 0.955, 0.94), (1.0, 1.0, 1.0))): q = g.noise(co, sc_, 3, 0.6); g.set(b.inputs["Base Color"], g.mix(m("MULTIPLY", sk, g.rng(q, 0.42, 0.75)), src("Base Color"), g.mix(1.0, src("Base Color"), wa, "MULTIPLY"))); g.set(b.inputs["Base Color"], g.mix(m("MULTIPLY", sk, g.rng(q, 0.58, 0.25)), src("Base Color"), g.mix(1.0, src("Base Color"), pa, "MULTIPLY")))
    # zones: oily middle, matte cheeks, moist lids and lips
    ro = m("ADD", src("Roughness"), m("MULTIPLY", cheek, O.get("z_cheek", 0.10))); ro = m("MULTIPLY_ADD", shine, -O.get("z_oil", 0.09), ro); ro = m("MULTIPLY_ADD", g.rng(lid, 0.3, 1.0), -O.get("z_lid", 0.07), ro); ro = m("MULTIPLY_ADD", lipm, -O.get("z_lip", 0.05), ro)
    if O.get("rough_var"): co = g.n("ShaderNodeTexCoord").outputs["Object"]; ro = m("ADD", ro, m("MULTIPLY", O["rough_var"], m("SUBTRACT", m("ADD", g.noise(co, 170, 3, 0.6), g.noise(co, 640, 2, 0.6)), 1.0)))  # skin oil lies unevenly: the glow breaks up instead of a plastic sheet
    if O.get("lip_matte"): ro = m("MAXIMUM", ro, m("MULTIPLY", lipm, O["lip_matte"]))  # velvet lips: a floor under the roughness
    # thickness: light travels further where little tissue is in the way
    sc = m("MULTIPLY", src("Subsurface Scale"), m("MULTIPLY_ADD", thin, O.get("thin_gain", 1.6), 1.0)); g.set(b.inputs["Subsurface Scale"], sc)
    rad = g.n("ShaderNodeMix", {"data_type": "VECTOR"}); g.set(rad.inputs[0], thin); rad.inputs[4].default_value = b.inputs["Subsurface Radius"].default_value[:]; rad.inputs[5].default_value = O.get("thin_radius", (1.25, 0.36, 0.18)); g.set(b.inputs["Subsurface Radius"], rad.outputs[1])
    # velvet: the finest down that is not modelled as strands
    g.set(b.inputs["Sheen Weight"], m("MULTIPLY", O.get("sheen", 0.10), m("MULTIPLY", m("SUBTRACT", 1.0, lipm), m("SUBTRACT", 1.0, m("MAXIMUM", inner, hid))))); b.inputs["Sheen Roughness"].default_value = 0.42; b.inputs["Sheen Tint"].default_value = (1.0, 0.86, 0.76, 1)
    # clear coat: thin and wet over the lips, the older weak one elsewhere
    slit = g.attr("slit"); g.set(b.inputs["Coat Weight"], m("MAXIMUM", m("MULTIPLY", src("Coat Weight"), m("MULTIPLY_ADD", lipm, -1.0, 1.0)) if O.get("lip_matte") else src("Coat Weight"), m("MULTIPLY", m("MULTIPLY", lipm, m("SUBTRACT", 1.0, slit)), O.get("lip_coat", 0.45) + (amt("gloss") if mk else 0.0)))); g.set(b.inputs["Coat Roughness"], m("MULTIPLY_ADD", lipm, O.get("lip_coat_rough", 0.20) - 0.27 - (0.35 * amt("gloss") if mk else 0.0), O.get("coat_rough", 0.27)))
    if O.get("hid_matte"): g.set(b.inputs["Coat Weight"], m("MULTIPLY", src("Coat Weight"), m("SUBTRACT", 1.0, hid))); g.set(b.inputs["Specular IOR Level"], m("MULTIPLY", src("Specular IOR Level"), m("MULTIPLY_ADD", hid, -O["hid_matte"], 1.0)))  # a light from behind sparkles on skin under hair
    # two lobes: 85 % wide, 15 % tight
    c = t.nodes.new("ShaderNodeBsdfPrincipled"); c.subsurface_method = b.subsurface_method
    for i, j in zip(b.inputs, c.inputs):
        if i.is_linked: t.links.new(i.links[0].from_socket, j)
        elif hasattr(i, "default_value") and i.type != "SHADER": j.default_value = i.default_value[:] if hasattr(i.default_value, "__len__") else i.default_value
    g.set(b.inputs["Roughness"], m("MINIMUM", m("MAXIMUM", m("MULTIPLY", ro, O.get("lobe_wide", 1.12)), 0.18), 0.85)); g.set(c.inputs["Roughness"], m("MAXIMUM", m("MULTIPLY", ro, O.get("lobe_tight", 0.58)), O.get("tight_min", 0.14)))
    mx = g.n("ShaderNodeMixShader"); g.set(mx.inputs[0], m("MULTIPLY", O.get("lobe_mix", 0.15), m("SUBTRACT", 1.0, hid) if O.get("hid_matte") else 1.0)); g.set(mx.inputs[1], b.outputs[0]); g.set(mx.inputs[2], c.outputs[0]); t.links.new(mx.outputs[0], g.out.inputs[0]); return mt


def clear(name, ior=1.337, rough=0.0, tint=(1, 1, 1)):
    """Refracts for the camera, lets light through for shadows (no caustics needed to light the iris)."""
    g = G(name); r = g.n("ShaderNodeBsdfGlass", Roughness=rough, IOR=ior, Color=tint); q = g.n("ShaderNodeBsdfTransparent"); m = g.n("ShaderNodeMixShader"); lp = g.n("ShaderNodeLightPath")
    g.set(m.inputs[0], g.math("MAXIMUM", lp.outputs["Is Shadow Ray"], lp.outputs["Is Diffuse Ray"])); g.set(m.inputs[1], r.outputs[0]); g.set(m.inputs[2], q.outputs[0]); g.t.links.new(m.outputs[0], g.out.inputs[0]); return g.m


def eyeball(O):
    g = G("eye3"); b, m = g.b, g.math; a, ph, lidd, side = (g.attr(k) for k in ("ang", "phi", "lidd", "corner")); co = g.n("ShaderNodeTexCoord").outputs["Object"]; ir = O.get("iris_deg", 24.8); pu = O.get("pupil_deg", 8.6)
    def fib(n, s, d):
        c = g.n("ShaderNodeCombineXYZ", X=m("MULTIPLY", m("SINE", ph), n), Y=m("MULTIPLY", m("COSINE", ph), n), Z=m("MULTIPLY", a, s)); return g.noise(c.outputs[0], 5.0, d, 0.62)
    f1, f2 = fib(7.0, 0.05, 5), fib(2.2, 0.10, 3); wob = m("MULTIPLY_ADD", f2, 3.0, -1.5)
    c = g.mix(g.rng(m("ADD", a, wob), pu + 1.0, pu + 7.0), O.get("iris_in", (0.115, 0.055, 0.026)), O.get("iris_out", (0.058, 0.028, 0.0145))); c = g.mix(m("MULTIPLY", g.rng(f1, 0.44, 0.66), 0.75), c, O.get("iris_fib", (0.205, 0.105, 0.050))); c = g.mix(m("MULTIPLY", g.rng(f1, 0.46, 0.30), 0.7), c, O.get("iris_gap", (0.016, 0.008, 0.005)))
    c = g.mix(g.rng(m("ADD", a, m("MULTIPLY", wob, 0.5)), ir - O.get("limbal_deg", 6.0), ir - O.get("limbal_in", 0.8)), c, O.get("limbal_col", (0.0085, 0.0055, 0.005))); c = g.mix(g.rng(a, pu + 0.5, pu - 0.4), c, (0.0012, 0.0012, 0.0012))
    n = g.noise(co, 420, 4, 0.7); v = m("MULTIPLY", g.rng(m("ABSOLUTE", m("SUBTRACT", n, 0.5)), 0.020, 0.0), g.rng(a, 36, 70))
    s = g.mix(g.rng(a, 27, 62), O.get("white_a", (0.60, 0.535, 0.50)), O.get("white_b", (0.555, 0.36, 0.32))); s = g.mix(m("MULTIPLY", v, 0.40), s, (0.50, 0.12, 0.09)); s = g.mix(m("MULTIPLY", side, 0.45), s, (0.56, 0.27, 0.23))
    white = g.rng(a, ir - 1.3, ir + 2.0); c = g.mix(white, c, s)
    c = g.mix(m("MULTIPLY", g.rng(lidd, O.get("lid_shade_mm", 3.4) * 1e-3, 0.0), O.get("lid_shade", 0.62)), c, g.mix(1.0, c, (0.34, 0.25, 0.23), "MULTIPLY"))  # contact shade under the upper lid
    g.set(b.inputs["Base Color"], c); b.inputs["Roughness"].default_value = 0.42; g.set(b.inputs["Specular IOR Level"], m("MULTIPLY", white, 0.35)); b.inputs["IOR"].default_value = 1.40
    b.subsurface_method = "RANDOM_WALK"; g.set(b.inputs["Subsurface Weight"], m("MULTIPLY", g.rng(a, ir + 0.5, ir + 4), 0.75)); b.inputs["Subsurface Radius"].default_value = (1.0, 0.55, 0.42); b.inputs["Subsurface Scale"].default_value = 0.0011
    g.set(b.inputs["Coat Weight"], g.rng(a, ir + 5.0, ir + 8.0)); b.inputs["Coat Roughness"].default_value = 0.035; b.inputs["Coat IOR"].default_value = 1.337  # tear film outside the cornea
    h = m("MULTIPLY", g.noise(co, 700, 2, 0.5), 0.05); bu = g.n("ShaderNodeBump", Height=h, Strength=0.6, Distance=0.001); g.set(b.inputs["Coat Normal"], bu.outputs[0]); return g.m


def hair3(name, O):
    g = G(name); h = g.n("ShaderNodeBsdfHairPrincipled", {"model": "CHIANG", "parametrization": "COLOR" if O.get("hair_col") else "MELANIN"}); I = h.inputs
    for k, v in (("Melanin", O.get("melanin", 0.80)), ("Melanin Redness", O.get("redness", 0.42)), ("Roughness", O.get("hair_rough", 0.30)), ("Radial Roughness", O.get("hair_radial", 0.52)), ("Random Color", 0.22), ("Random Roughness", 0.20), ("Coat", 0.0), ("Color", (*O.get("hair_col", (0, 0, 0)), 1))):
        if k in I: I[k].default_value = v
    ior = O.get("hair_ior", 1.5); g.set(I["IOR"], g.math("MULTIPLY_ADD", g.attr("dull"), O.get("root_ior", 1.12) - ior, ior)); g.set(I["Offset"], np.radians(2.5)); o = h.outputs[0]
    if O.get("hair_along"):  # strands running along the line of sight mirror the lights uncoloured (grazing angle, any IOR) and turn grey: there they shade each other instead
        q = g.n("ShaderNodeNewGeometry"); d = g.n("ShaderNodeVectorMath", {"operation": "DOT_PRODUCT"}); g.t.links.new(q.outputs["Tangent"], d.inputs[0]); g.t.links.new(q.outputs["Incoming"], d.inputs[1])
        df = g.n("ShaderNodeBsdfDiffuse"); df.inputs["Color"].default_value = (*O.get("hair_along_col", (0.012, 0.007, 0.005)), 1); mx = g.n("ShaderNodeMixShader"); g.set(mx.inputs[0], g.math("MULTIPLY", g.rng(g.math("ABSOLUTE", d.outputs["Value"]), 0.60, 0.92), O["hair_along"])); g.t.links.new(o, mx.inputs[1]); g.t.links.new(df.outputs[0], mx.inputs[2]); o = mx.outputs[0]
    g.t.links.new(o, g.out.inputs[0]); return g.m


def soft(name, melanin, red, rough, col=None):
    g = G(name); h = g.n("ShaderNodeBsdfHairPrincipled", {"model": "CHIANG", "parametrization": "COLOR" if col else "MELANIN"})
    for k, v in (("Melanin", melanin), ("Melanin Redness", red), ("Roughness", rough), ("Radial Roughness", 0.5), ("Random Color", 0.2), ("Random Roughness", 0.15), ("Color", (*(col or (0, 0, 0)), 1))):
        if k in h.inputs: h.inputs[k].default_value = v
    g.t.links.new(h.outputs[0], g.out.inputs[0]); return g.m


def turn(v, c, d):
    """Rotates points about c so that +Z looks along d."""
    d = d / np.linalg.norm(d); x = np.cross([0, 1.0, 0], d); x /= np.linalg.norm(x); return (v - c) @ np.stack([x, np.cross(d, x), d]) + c


def corner_patch(z, i, c, r, s, k0, mm, O, mesh):
    """Inner corner: the visible white ends millimetres before the corner of the lids, a smooth sheet carries it on to the tip and turns pink there. conj = reach over the ball from the end of the opening, sag of the lower edge, white end, pink end (mm from the tip)."""
    q = O["conj"]; up = z["upper%d" % i].astype("f8"); up = up[np.argsort(np.abs(up[:, 0]))]; x0 = abs(k0[0]); x1 = np.abs(mm[:, 0]).min() + q[0] * 1e-3; lo = mm[mm[:, 1] < c[1]]; lo = lo[np.argsort(np.abs(lo[:, 0]))]; e = np.array([np.interp(x1, np.abs(lo[:, 0]), lo[:, j]) for j in range(3)])
    n, m = 60, 28; t = np.linspace(0, 1, n); x = x0 + (x1 - x0) * t; yu = np.interp(x, np.abs(up[:, 0]), up[:, 1]); yl = k0[1] + (e[1] - k0[1]) * t - q[1] * 1e-3 * np.sin(np.pi * t); yu = np.maximum(yu, yl + 5e-5); w = np.linspace(0, 1, m); X = np.repeat(x[:, None], m, 1); Y = yl[:, None] * (1 - w) + yu[:, None] * w
    sk = z["v"].astype("f8"); sk = np.r_[sk[(np.abs(sk[:, 0] * s - x0 - 0.004) < 0.008) & (np.abs(sk[:, 1] - k0[1]) < 0.009) & (sk[:, 2] > k0[2] - 0.006)], mm + [0, 0, 0.0004]]; d2 = (X.reshape(-1, 1) * s - sk[None, :, 0]) ** 2 + (Y.reshape(-1, 1) - sk[None, :, 1]) ** 2
    lid = np.where(d2 < 0.00045 ** 2, sk[None, :, 2], -1).max(1).reshape(n, m); ball = c[2] + np.sqrt(np.maximum(r * r - (X * s - c[0]) ** 2 - (Y - c[1]) ** 2, 0)); base = np.maximum(lid, ball) + 0.00012; Z = base.copy()
    for _ in range(1500): p = np.pad(Z, 1, "edge"); Z = np.maximum(base, 0.25 * (p[2:, 1:-1] + p[:-2, 1:-1] + p[1:-1, 2:] + p[1:-1, :-2]))  # smooth hull over the tissue behind it
    for _ in range(20): p = np.pad(Z, 1, "edge"); Z = 0.25 * (p[2:, 1:-1] + p[:-2, 1:-1] + p[1:-1, 2:] + p[1:-1, :-2])
    v = np.stack([X * s, Y, Z], -1).reshape(-1, 3); a = np.arange(n * m).reshape(n, m); f = np.stack([a[:-1, :-1], a[1:, :-1], a[1:, 1:], a[:-1, 1:]], -1).reshape(-1, 4); f = f[:, ::-1] if s < 0 else f
    g = G("conj"); b = g.b; tip = g.attr("tip"); g.set(b.inputs["Base Color"], g.mix(g.rng(tip, q[2], q[3]), O.get("conj_white", (0.40, 0.325, 0.30)), O.get("conj_pink", (0.36, 0.13, 0.105)))); b.inputs["Roughness"].default_value = 0.45; tr = g.n("ShaderNodeBsdfTransparent"); mx = g.n("ShaderNodeMixShader"); g.set(mx.inputs[0], g.rng(g.attr("ends"), 0.0, 1.0)); g.set(mx.inputs[1], tr.outputs[0]); g.set(mx.inputs[2], b.outputs[0]); g.t.links.new(mx.outputs[0], g.out.inputs[0])
    o = [mesh("conj", v, f, g.m, attrs={"tip": ((X - x0) * 1e3).ravel(), "ends": np.clip((x1 - X) / 0.0022, 0, 1).ravel()})]; p = np.stack([x * s, yl, Z[:, 0]], 1)[::3]; v, f = tube(p, 0.00026 * np.interp(np.linspace(0, 1, len(p)), [0, 0.2, 0.7, 1], [0.3, 1, 1, 0.3])); o.append(mesh("conj_rim", v, f, flesh()))
    for x in o: x.visible_shadow = False  # it floats a little over the tissue: no outline of its own on the skin
    return o


def eyes(z, O, mesh, S):
    objs = []; L = z["lm"]; ir0 = O.get("iris_deg", 24.8)
    for i, e in enumerate(z["eye"]):
        c, r = e[:3].astype("f8"), float(e[3]); s = np.sign(c[0]); k = r / 0.015; ir = ir0 / k; d = np.array([0, 0, 1.0]) if "gaze_at" not in O else np.array(O["gaze_at"]) - c; upper = L[42:46] if s > 0 else L[36:40]; low = z["margin%d" % i]; low = low[np.argsort(low[:, 0])]
        # ball: white with a pit, the iris is a shallow bowl behind the cornea
        v, f, a, p = uv_ball((0, 0, 0), r, 160, 110); q = a < ir + 1.0; rim = r * np.cos(np.radians(ir + 1.0)); t = a[q] / (ir + 1.0); v[q, 2] = rim - O.get("iris_deep_mm", 0.55) * 1e-3 * (1 - t ** 3) + 0.00030 * np.exp(-((a[q] * k - 13) / 4.0) ** 2); v = turn(v + c, c, d)
        up = np.stack([np.interp(np.linspace(0, 1, 60), np.linspace(0, 1, 4), upper[:, j]) for j in range(3)], 1); up = c + (up - c) / np.linalg.norm(up - c, axis=1)[:, None] * r; ld = np.linalg.norm(v[:, None] - up[None], axis=2).min(1); ld = np.where(v[:, 1] > np.interp(v[:, 0], *(lambda o: (up[o, 0], up[o, 1]))(np.argsort(up[:, 0]))), 0, ld)
        cn = np.min([np.linalg.norm(v - x, axis=1) for x in (low[0], low[-1])], 0); objs.append(mesh("ball", v, f, eyeball(O), attrs={"ang": a * k, "phi": p, "lidd": ld, "corner": np.clip(1 - cn / 0.006, 0, 1) ** 1.5}))
        # cornea: steeper than the ball, meets it outside the limbus
        v, f, a, _ = uv_ball((0, 0, 0), 1.0, 160, 70, tmax=np.radians(ir + 6.5)); t = np.clip(a / (ir + 6.5), 0, 1); v = v * (r + O.get("cornea_mm", 0.62) * 1e-3 * (1 - t ** 2) ** 1.25 + 0.00006)[:, None]; o = mesh("cornea", turn(v + c, c, d), f, clear("cornea")); objs.append(o)
        # tear line: a thin wet bead where the lower lid meets the ball
        m = low[::3]; w = m - c; m = c + w / np.linalg.norm(w, axis=1)[:, None] * (r + 0.00012) + [0, 0.00015, 0]; t = np.linspace(0, 1, len(m)); v, f = tube(m, O.get("tear_mm", 0.26) * 1e-3 * np.sin(np.pi * np.clip(t, 0.05, 0.95)) ** 0.5, 10); objs.append(mesh("tear", v, f, clear("tear", 1.337, 0.03)))
        mm = z["margin%d" % i]; ci = mm[np.argmin(np.abs(mm[:, 0]))]; k0 = L[42 if s > 0 else 39]; v, f, _, _ = uv_ball((0, 0, 0), 1.0, 32, 18)
        if O.get("conj"): objs += corner_patch(z, i, c, r, s, k0, mm, O, mesh)
        else: objs.append(mesh("caruncle", v * [0.0024, 0.0016, 0.0022] + [0.5 * (ci[0] + k0[0]) + s * 0.0003, 0.5 * (ci[1] + k0[1]) + 0.0002, k0[2] - 0.0036] , f, flesh()))
        p = mm[::4]; t = np.linspace(0, 1, len(p)); v, f = tube(p + [0, -0.00012, 0.0], 0.00036 * np.sin(np.pi * np.clip(t, 0.05, 0.95)) ** 0.4); objs.append(mesh("waterline", v, f, flesh()))
        if O.get("lash_line_mm") and "upper%d" % i in z.files:  # the dense roots of the upper lashes read as one dark line, a little longer than the lid at the outer corner
            u = z["upper%d" % i]; u = u[np.argsort(np.abs(u[:, 0]))][::4]; e = u[-1] - u[-4]; u = np.r_[u, u[-1] + e / np.linalg.norm(e) * np.array([[0.0007], [0.0015]]) + [[0, 0.0002, -0.0003], [0, 0.0005, -0.0008]]]
            t = np.linspace(0, 1, len(u)); v, f = tube(u + [0, 0.0001, 0.0001], O["lash_line_mm"] * 1e-3 * np.interp(t, [0, 0.12, 0.6, 0.9, 1], [0.15, 0.55, 1.0, 0.9, 0.1])); objs.append(mesh("lashline", v, f, dark()))
        if "mk_wing%d" % i in z.files and O.get("makeup"):
            w = O.get("mk", 1.0) * O["makeup"].get("liner", 0.0); u = z["mk_wing%d" % i].astype("f8"); t = np.linspace(0, 1, len(u))
            if w > 0: v, f = tube(u, O["makeup"].get("wing_r_mm", 0.34) * w * 1e-3 * np.interp(t, [0, 0.12, 0.45, 1], [0.5, 1.0, 0.8, 0.08])); objs.append(mesh("wing", v, f, dark("wing")))
    return objs


def dark(name="lashline"):
    g = G(name); g.b.inputs["Base Color"].default_value = (0.012, 0.007, 0.006, 1); g.b.inputs["Roughness"].default_value = 0.7; g.b.inputs["Specular IOR Level"].default_value = 0.1; return g.m


def build(name, z, O, mesh, mat, S):
    if "look" in z.files: O = {**{k: tuple(q) if isinstance(q, list) else q for k, q in json.loads(str(z["look"])).items()}, **O}
    at = {k[2:]: z[k] for k in z.files if k.startswith("a_")}; objs = [mesh(name, z["v"], z["f"], skin(O), attrs=at)] + eyes(z, O, mesh, S)
    for k, c in (("teeth", (0.60, 0.55, 0.47, 1)), ("gums", (0.40, 0.12, 0.11, 1)), ("tongue", (0.40, 0.12, 0.11, 1))): objs.append(mesh(k, z["p_%s_v" % k], z["p_%s_f" % k], mat(k, Base_Color=c, Roughness=0.3)))
    n = int(z["n_lash"]); objs.append(strands("lash", z["hair"][:n], z["hair_r"][:n], soft("lash", 1.0, 0.2, 0.35), S)); objs.append(strands("brow", z["hair"][n:], z["hair_r"][n:] * O.get("brow_r", 1.0), soft("brow", O.get("brow_melanin", 0.62), O.get("brow_redness", 0.25), 0.42, O.get("brow_col")), S))
    if "mk_lash" in z.files and O.get("makeup") and O.get("mk", 1.0) * O["makeup"].get("mascara", 0) > 0: objs.append(strands("mk_lash", z["mk_lash"], z["mk_lash_r"] * O.get("mk", 1.0) * O["makeup"]["mascara"], dark("mascara"), S))
    if O.get("fuzz", 1): objs.append(strands("fuzz", z["fuzz"], z["fuzz_r"] * O.get("fuzz_r", 1.25), soft("fuzz", 0.10, 0.5, 0.45), S))
    if "groom" in z.files: objs.append(strands("groom", z["groom"], z["groom_r"], hair3("groom", O), S, z["groom_dull"]))
    if O.get("glint"):
        for o in objs:
            if o.type == "CURVES": o.visible_glossy = False
    return objs
