"""Maps of skin_maps.py -> the number tables of the skin, in the formats the map generator of Nobody (MIT) reads.
Grids of 48, 64, 96 and 104 cells, relief and colour strokes, creases, spots, ears, eye region 2 x 16 x 12 cells."""
import json

import numpy as np
from scipy import ndimage

import stroke_fit as sf
from skin_maps import MM, N, blurred

CODE = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
RELIEF = 0.55  # mm of height per unit of ln brightness and mm of stroke width: a groove looks dark because it is steep
blur = ndimage.gaussian_filter
letters = lambda v: "".join(CODE[i] for i in np.asarray(v, int).ravel())  # noqa: E731


def grid(a, spline=False, low=None, high=None):
    """[size, low, high, text]: 6 bits, difference to the cell before."""
    a = np.asarray(a, float)
    if spline:
        a = ndimage.spline_filter(np.pad(a, 4, mode="edge"), 3, mode="mirror")[4:-4, 4:-4]
    lo = float(a.min() if low is None else low)
    hi = float(a.max() if high is None else high)
    q = np.round(np.clip((a.ravel() - lo) / max(hi - lo, 1e-9), 0, 1) * 63).astype(int)
    return [a.shape[0], round(lo, 5), round(hi, 5), letters(np.diff(np.r_[0, q]) % 64)]


def predicted(a, step):
    """n x n x 2 numbers as differences to the plane through the three neighbours before (closed loop, so errors do not add up)."""
    n, text = a.shape[0], []
    want = np.round(a / step).astype(int)
    P = np.zeros((n + 1, n + 1, 2), int)
    for k in range(2):
        for j in range(n):
            for i in range(n):
                g = P[j, i + 1, k] + P[j + 1, i, k] - P[j, i, k]
                d = int(np.clip(want[j, i, k] - g, -32, 31))
                P[j + 1, i + 1, k] = g + d
                text.append(d + 32)
    return letters(text)


def cells(a, n, box=(0, 0, 1, 1)):
    """Means of a map over n x n cells of a box of the square (u0, v0, width, height)."""
    s = a.shape[0]
    a = blur(a, 0.35 * box[2] * s / n)
    at = [(box[k] + (np.arange(n) + 0.5) / n * box[2 + k]) * s - 0.5 for k in (1, 0)]
    return ndimage.map_coordinates(a, np.meshgrid(*at, indexing="ij"), order=1, mode="nearest")


def spread(g, box=(0, 0, 1, 1), spline=False):
    """The way back: what the generator reads from a grid, at N x N."""
    n = g.shape[0]
    at = [np.clip(((np.arange(N) + 0.5) / N - box[k]) / box[2 + k] * n - 0.5, 0, n - 1) for k in (1, 0)]
    return ndimage.map_coordinates(g, np.meshgrid(*at, indexing="ij"), order=3 if spline else 1, mode="nearest", prefilter=spline)


def split12(mm):
    q = np.clip(np.floor(mm / 400 * 4096), 0, 4095).astype(int)
    return letters(q >> 6), letters(q & 63)


def atom_table(rows, e, colour):
    x, y, turn, code = rows[:, :4].T
    order = np.lexsort((x, y))
    rows, (x, y, turn, code) = rows[order], (v[order] for v in (x, y, turn, code))
    (yh, yl), (xh, xl) = split12(y), split12(x)
    if colour:
        p, q = (np.clip(np.round(rows[:, 4 + k] / e * 31) + 31, 0, 62) for k in (0, 1))
    else:
        m = np.abs(rows[:, 4])
        p = np.clip(np.round((np.log(np.maximum(m, 1e-6)) - e[0]) / (e[1] - e[0]) * 27), 0, 27)
        odd = code >= 100
        q = np.where(odd, 6, 0) + np.where(rows[:, 4] < 0, 12, 0)
        code = code % 100
    return [len(rows), yh, xh, yl, xl, letters(turn * 64 // sf.TURNS), letters(code), letters(p), letters(q)]


def walk_text(q, depth):
    """A fine line as a start, a direction and turns of 4 degrees every 1.5 mm."""
    d = np.r_[0, np.cumsum(np.linalg.norm(np.diff(q, axis=0), axis=1))]
    n = int(min(40, d[-1] // 1.5))
    if n < 2:
        return ""
    p = np.stack([np.interp(np.arange(n + 1) * 1.5, d, q[:, k]) for k in (0, 1)], 1)
    v = p[1] - p[0]
    a = int(round(np.arctan2(v[1], v[0]) / np.pi * 32)) % 64
    k = int(np.clip(round(15 * np.log(depth / 0.006) / np.log(16)), 0, 15))
    (xh, xl), (yh, yl) = split12(p[0, 0]), split12(p[0, 1])
    text, ang, at = xh + xl + yh + yl + CODE[a] + CODE[n] + CODE[k * 4], a / 32 * np.pi, p[0].copy()
    for j in range(n + 1):
        t = 8
        if j:
            at = at + 1.5 * np.array([np.cos(ang), np.sin(ang)])
        if 0 < j < n:
            w = p[j + 1] - at
            turn = (np.arctan2(w[1], w[0]) - ang + np.pi) % (2 * np.pi) - np.pi
            t = int(np.clip(round(np.degrees(turn) / 4 + 7.5), 0, 15))
            ang += np.radians((t - 7.5) * 4)
        text += CODE[t * 4 + 2]
    return text


EYE_RELIEF = [(0.1, 0.5), (0.1, 1.1), (0.1, 2.2), (0.16, 0.8), (0.16, 1.7), (0.16, 3.4), (0.26, 0.9), (0.26, 2), (0.26, 4.2), (0.42, 1.4), (0.42, 3), (0.42, 6.5), (0.7, 2), (0.7, 5), (1.15, 3), (1.15, 7)]
EYE_COLOUR = [(0.55, 1.5), (0.55, 3.5), (0.55, 6), (0.8, 2.1), (0.8, 4.5), (2.4, 6.2), (1, 2.6), (1, 5.5), (1, 9), (1.8, 4.7), (1.8, 9), (1.8, 15), (3, 7.8), (3, 14), (5, 13), (5, 22)]
EYE_BOX = [(1272, 2482, 729, 492), (2083, 2462, 729, 491)]  # texels of 4096; part of the texture layout


def eye_table(box, light, colour, trust):
    """Strokes around one eye: 16 x 12 cells, five letters each; then eight letters per cell for the plates between them."""
    x0, y0, w, h = (v / 4096 * N for v in box)
    a, b = int(y0 + h / 2) - 256, int(x0 + w / 2) - 256
    cut = np.s_[..., a:a + 512, b:b + 512]
    inside = np.zeros((N, N))
    inside[int(y0) + 2:int(y0 + h) - 2, int(x0) + 2:int(x0 + w) - 2] = 1
    t = trust * inside
    texts, tops = [], []
    for kind, (target, shapes, count) in enumerate(((light[None], EYE_RELIEF, 420), (colour, EYE_COLOUR, 110))):
        use = [(s, l, "dot" if kind else "even", i) for i, (s, l) in enumerate(shapes) if s >= (0 if kind else 0.2)]
        rows, _ = sf.strokes(target[cut], t[cut], use, count, rounds=6, near=1.0 if kind == 0 else 1.6)
        amp = rows[:, 4:] if kind else np.stack([rows[:, 4] * RELIEF * np.array([s for s, _ in shapes])[rows[:, 3].astype(int)], 0 * rows[:, 4]], 1)
        top = float(max(np.abs(amp).max(), 0.02))
        px, py = (rows[:, 0] / MM + b - x0) / w * 16, (rows[:, 1] / MM + a - y0) / h * 12
        cx, cy = np.clip(px.astype(int), 0, 15), np.clip(py.astype(int), 0, 11)
        code = np.round(15 * (np.abs(amp) / top) ** (1 / 1.6)) * np.sign(amp) + 15
        value = ((((np.clip((px - cx) * 32, 0, 31).astype(int) << 5 | np.clip((py - cy) * 32, 0, 31).astype(int)) << 6 | (rows[:, 2].astype(int) * 64 // sf.TURNS)) << 4 | rows[:, 3].astype(int)) << 5 | code[:, 0].astype(int)) << 5 | code[:, 1].astype(int)
        cell = cy * 16 + cx
        text = letters(np.minimum(np.bincount(cell, minlength=192), 63))
        for c in range(192):
            for v in value[cell == c][:63]:
                text += letters([(v >> s) & 63 for s in (24, 18, 12, 6, 0)])
        texts.append(text)
        tops.append(round(top, 4))
    # plates between the creases: strength from what the picture shows at 0.3 to 1 mm, direction from the same signal
    band = blur(light, 0.3 / MM) - blur(light, 1.0 / MM)
    power = np.sqrt(blurred(band ** 2, trust, 1.5 / MM)[0])
    grain = sf.direction(light, trust, 1.0, 8)
    plate = ""
    for c in range(192):
        y, x = int(y0 + (c // 16 + 0.5) * h / 12), int(x0 + (c % 16 + 0.5) * w / 16)
        g, turn = grain[y, x], np.arctan2(grain[y, x, 1], grain[y, x, 0]) / 2 % np.pi
        height = min(0.04, power[y, x] * RELIEF * 0.35)
        plate += letters([np.clip(round(height / 0.1 * 63), 0, 63), int(round(turn / np.pi * 16)) % 64, np.clip(round(np.hypot(*g) * 30), 0, 63), 30, 18, 6, 32, 32])
    return dict(kutu=list(box), en=tops + [0.1], t=texts + [plate])


def ear_table(place, pigment, trust, ear, side, count=449):
    at = np.argwhere((ear > 0.5) & (np.sign(place[..., 0]) == side))
    rng = np.random.default_rng(1)
    at = at[rng.permutation(len(at))[:6000]]
    P = place[at[:, 0], at[:, 1]]
    pick, far = [0], np.linalg.norm(P - P[0], axis=1)
    for _ in range(count - 1):  # evenly spread over the ear
        i = int(np.argmax(far))
        pick.append(i)
        far = np.minimum(far, np.linalg.norm(P - P[i], axis=1))
    P, at = P[pick], at[pick]
    v = np.c_[P, pigment[at[:, 0] // 2, at[:, 1] // 2], np.full(count, 0.82)]
    box = np.stack([v.min(0), v.max(0) + 1e-3], 1)
    return [count, np.round(box, 4).ravel().tolist()] + [letters(np.round((v[:, k] - box[k, 0]) / (box[k, 1] - box[k, 0]) * 63)) for k in range(6)]


def build(maps, who):
    """All skin tables of a person as {file: text} plus the numbers the person's row needs."""
    m = np.load(maps)
    big = lambda a: ndimage.zoom(a, N // a.shape[0], order=1)  # noqa: E731
    m = dict(m)
    gain = np.log(who["skin_gain"]).astype("f4")  # melanin, blood: the generator adds its own on top of the tables
    m["base"], m["pigment"] = m["base"] + gain, m["pigment"] + gain
    base, on, lips, seen = m["base"], m["on"], m["lips"], m["seen"]
    lip_far = ndimage.distance_transform_edt(~lips) * MM
    pig = np.stack([big(m["pigment"][..., k]) for k in (0, 1)])
    ear = big(m["ear"])
    own = np.clip(blur(((m["brow"] > 5) & (m["lash"] > 1.6) & (lip_far > 1.2) & on & (ear < 0.05) & (seen > 0.6)).astype(float), 4) * 1.6 - 0.6, 0, 1)
    whole = ndimage.binary_fill_holes((seen > 0.3) | (m["brow"] < 8) | (m["lash"] < 3) | lips)
    inner = np.clip((ndimage.distance_transform_edt(whole) * MM - 3) / 4, 0, 1)  # hair and the rim of the head leave false strokes behind
    own *= np.where(ndimage.binary_dilation(m["brow"] < 9, iterations=2) | (m["lash"] < 6), 1, inner)
    limit = np.array([0.55, 0.6])[:, None, None]  # farther than this from the mean is shading the model of the light did not explain
    skin = np.clip(pig, base[:, None, None] - limit, base[:, None, None] + limit)
    skin = np.where(lips, skin * 0 + base[:, None, None], skin)
    skin = np.stack([blurred(skin[k], (~lips).astype(float) + 1e-4, 2.0)[0] for k in (0, 1)])
    y, z = big(m["place"][..., 1]), big(m["place"][..., 2])
    jaw = -88 + (90 - np.clip(z, 0, 90)) * 0.5
    neck = np.clip((jaw + 2 - y) / 8, 0, 1) * on
    calm = np.stack([blurred(skin[k], big(m["trust"]) * neck + 1e-4, 14 / MM)[0] for k in (0, 1)])  # the pictures only show the neck in shadow
    calm = base[:, None, None] + np.clip(calm - base[:, None, None], -0.15, 0.15)
    skin = skin * (1 - neck) + calm * neck
    mel, blood = (float(np.exp(v)) for v in base)
    spot_zone = own * (1 - neck)
    slope = blur(np.abs(blur(m["fine"][..., 0], 0.6 / MM)), 0.8 / MM)
    own *= np.clip((0.16 - slope) / 0.07, 0, 1)  # a wide strong step is the edge of a form that sits a little beside the mesh, not skin
    own *= 1 - neck
    fine = m["fine"].transpose(2, 0, 1) * own
    keep = np.clip(blur((big(m["trust"]) > 0.25) * 1.0, 24) * 1.3 - 0.2, 0, 1) * (ear < 0.3)  # where the learned grid may speak
    T = {}

    # slow colour: 48 cells for the base, 96 for the measured skin, 104 for what both miss
    n48 = np.stack([cells(skin[k] - base[k], 48) for k in (0, 1)], -1)
    n48[..., 1] += np.log(1 / 0.9) * (1 - who["male"])  # the generator lowers the blood of women by this factor
    step = 4 * np.log(4) / 127
    T["doku/renkharita.ts"] = "export const RENK_N = 48;\nexport const RENK_ADAM = '%s';\n" % predicted(n48, step)
    T["doku/renkharita2.ts"] = "export const RENK2_ADAM = '%s';\n" % ("g" * (2 * 48 * 48))
    g96 = [cells(skin[k], 96) for k in (0, 1)]
    box = (0.2, 0.27, 0.6, 0.6)
    pr = cells(keep, 96)
    mid = []
    for k in (0, 1):
        a = spread(n48[..., k] + base[k] - (k == 1) * np.log(1 / 0.9) * (1 - who["male"]))
        r = skin[k] - (spread(g96[k], spline=True) * keep + a * (1 - keep))
        mid.append(cells(r, 104, box))
    zero = [104, 0, 0, "A" * 104 * 104]
    T["doku/ortaharita.ts"] = "export const ORTA_KUTU = [0.2, 0.27, 0.6, 0.6];\nexport const ORTA_ADAM: Record<string, (number | string)[]> = %s;\n" % json.dumps(
        dict(mel=grid(mid[0], low=-0.6, high=0.6), kan=grid(mid[1], low=-0.6, high=0.6), ok=zero))
    under = np.clip(1 - 2.5 * cells(blur(keep, 10), 64), 0, 1) * (cells(ear, 64) < 0.2)
    T["doku/yanharita.ts"] = "export const YAN_KUTU = [0, 0, 1, 1];\nexport const YAN_ADAM: Record<string, (number | string)[]> = %s;\n" % json.dumps(
        dict(mel=grid(cells(skin[0], 64)), kan=grid(cells(skin[1], 64)), ok=[64, 0.8, 0.8, "A" * 4096], pay=grid(under, low=0, high=1)))

    # single marks, then strokes of pigment for everything finer than the grids
    full = fine[1:].copy()
    dark = m["fine"][..., 1] - m["fine"][..., 0] / 0.2  # an isolated round dark spot is pigment, not relief (0.2: slope of ln colour by ln melanin)
    marks = sf.spots(dark * spot_zone, m["fine"][..., 2] * spot_zone, spot_zone * (lip_far > 4) * (m["lash"] > 7) * (ndimage.distance_transform_edt(whole) * MM > 11))
    print("marks", len(marks), marks[:8].round(2).tolist())
    yy, xx = np.indices((N, N))
    for x, y, r, a, b in marks:
        g = np.exp(-((xx * MM - x) ** 2 + (yy * MM - y) ** 2) / (1.2 * r * r))
        full[0] -= g * np.log(a)
        full[1] -= g * np.log(b)
    lo, hi = int(56 / MM), int(56 / MM) + 1472  # 56 .. 343 mm holds the face and the neck
    cut = np.s_[..., lo:hi, lo:hi]
    widths, ratio = (0.28, 0.45, 0.8, 1.5), (2.65, 5.5, 13)
    rows, rest = sf.strokes(full[cut], own[cut], [(s, s * r, "dot", i * 4 + j) for i, s in enumerate(widths) for j, r in enumerate(ratio)], 17196, rounds=8, near=1.0)
    rows[:, :2] += lo * MM
    top = float(np.quantile(np.abs(rows[:, 4:]), 0.999))
    colour = atom_table(rows, top, True)
    print("colour strokes", len(rows), "explained %.0f %%" % (100 * (1 - (rest ** 2).sum() / ((full[cut] * own[cut]) ** 2).sum())), "largest %.2f" % top)
    left = np.zeros_like(full)
    left[cut] = rest

    light = fine[0]
    folds = sf.lines(-light[cut], (own * (lip_far > 3) * (inner > 0.6))[cut])
    folds = [(q + lo * MM, s) for q, s in folds]
    length = lambda q: np.linalg.norm(np.diff(q, axis=0), axis=1).sum()  # noqa: E731
    long = [(q, s) for q, s in folds if length(q) >= 14 and s > (0.075 if q[:, 1].mean() < 118 else 0.12)][:40]
    short = [(q, s) for q, s in folds if length(q) < 14][:300]
    zone = lambda q: "alin" if q[:, 1].mean() > 292 else "gozalti" if q[:, 1].mean() > 232 and abs(q[:, 0].mean() - 200) < 55 else "boyun" if q[:, 1].mean() < 118 else "yanak"  # noqa: E731
    pack = lambda q: q[::4].round(1).ravel().tolist()  # noqa: E731
    table = lambda name, rows: "export const %s: [string, number, number, number[]][] = %s;\n" % (name, json.dumps(rows))  # noqa: E731
    lids = lambda q: zone(q) == "gozalti" and np.abs(q[:, 0] - 200).min() > 22 and q[:, 1].min() > 246  # noqa: E731  edges of nose and lips are forms of the mesh already
    creases = [[zone(q), 0.7, round(min(0.03, RELIEF * 0.6 * s), 3), pack(q)] for q, s in long if lids(q) or zone(q) in ("boyun", "alin")]
    print("creases", len(creases), "fine lines", len(short), [(c[0], c[2], round(length(q))) for c, (q, _) in zip(creases, long)][:8])
    T["doku/egriler.ts"] = table("EGRI_ADAM", [c for c in creases if c[0] != "boyun"])
    T["doku/hedefiz.ts"] = table("CIZGI_ADAM", []) + "export const LEKE_ADAM: number[] = %s;\n" % json.dumps(marks.round(2).ravel().tolist())
    T["neck"] = table("BOYUN_EGRI", [c for c in creases if c[0] == "boyun"])
    web = "".join(walk_text(q, np.clip(RELIEF * 0.45 * s, 0.006, 0.09)) for q, s in short) or walk_text(np.array([[200.0, 330], [204, 330]]), 0.006)
    way = sf.direction(light, own)
    way = np.stack([cells(way[..., k] * own, 48) for k in (0, 1)], -1)
    T["doku/cizgisozluk.ts"] = "export const SOZLUK_ADAM = '%s';\n" % web

    shapes = [(s, h, k, i * 4 + j + (100 if k == "odd" else 0)) for i, s in enumerate((0.3, 0.5, 0.85, 1.45)) for j, h in enumerate((1.3, 2.4, 4.4, 8.0)) for k in ("even", "odd") if h >= 1.5 * s and (k == "even" or (s > 0.8 and j % 2))]
    rows, rest = sf.strokes(light[cut][None], own[cut], shapes, 12000, rounds=7, near=1.0)
    rows[:, :2] += lo * MM
    rows[:, 4] *= RELIEF * np.array([0.3, 0.5, 0.85, 1.45])[(rows[:, 3].astype(int) % 100) // 4]
    rows[:, 4] = 0.06 * np.tanh(rows[:, 4] / 0.06)  # deeper marks are shading, not relief of the skin
    e = [float(np.log(np.quantile(np.abs(rows[:, 4]), 0.02))), float(np.log(np.quantile(np.abs(rows[:, 4]), 0.999)))]
    relief = atom_table(rows, e, False)
    print("relief strokes", len(rows), "explained %.0f %%" % (100 * (1 - (rest ** 2).sum() / ((light[cut] * own[cut]) ** 2).sum())), "height %.4f mm mean, %.3f most" % (np.abs(rows[:, 4]).mean(), np.exp(e[1])))
    dry = np.zeros_like(light)
    dry[cut] = rest[0]

    # what the strokes leave: strength of the generated fine grain
    rms = lambda a: np.sqrt(np.maximum(blurred(a * a, own + 1e-3, 3.0 / MM)[0], 0))  # noqa: E731
    fill = lambda a: np.where(own > 0.3, a, np.median(a[own > 0.8]))  # noqa: E731
    lines_band = blur(light, 0.35 / MM) - blur(light, 1.1 / MM)
    gloss = big(m["light"])
    gloss = blurred(np.clip(gloss, -0.2, 0.35), own + 1e-3, 5 / MM)[0] * keep
    parla, rough = np.clip(1 + 1.6 * gloss, 0.7, 1.6), np.clip(1 - 0.7 * gloss, 0.8, 1.2)
    g64 = lambda a: grid(cells(a, 64), low=0)  # noqa: E731
    O = dict(ph=grid(cells(own, 96), low=0, high=1), pr=grid(pr, low=0, high=1), hlo=grid(np.zeros((96, 96)), low=0, high=1),
             hin=g64(fill(rms(dry)) * RELIEF * 0.25), mel=grid(g96[0], spline=True), kan=grid(g96[1], spline=True), ok=[64, 0.8, 0.8, "A" * 4096],
             gm=g64(fill(rms(left[0]))), gk=g64(fill(rms(left[1]))), hor=g64(fill(rms(dry)) * RELIEF * 0.2),
             parla=grid(cells(parla, 64)), puruz=grid(cells(rough, 64)), goz=grid(cells(own, 64) * 0.5, low=0, high=1),
             kab=relief, kabO=[round(v, 4) for v in e], renk=colour, renkO=[round(top, 4)],
             en=[0.3, 0.5, 0.85, 1.45, 1.3, 2.4, 4.4, 8.0, 0.28, 0.45, 0.8, 1.5, 2.65, 5.5, 13.0, 0.0])
    T["doku/ogrenci.ts"] = "export const OGRENCI: Record<string, (number | string)[]> = %s;\n" % json.dumps(O)
    web_power = cells(fill(rms(lines_band)) * RELIEF * 0.6 * 1000 * (ear < 0.3), 48)
    T["doku/dokuharita.ts"] = "export const DOKU_ADAM: Record<string, (number | string)[]> = %s;\nexport const YON2_ADAM = '%s';\n" % (
        json.dumps(dict(aGuc=grid(np.clip(web_power, 0, 13), low=0), aOlcek=[48, 0.15, 0.15, "A" * 48 * 48])), predicted(np.clip(way, -0.75, 0.75), 1 / 40))
    print("cell net %.1f um, grain %.4f mm, left melanin %.3f blood %.3f" % (np.median(web_power), np.median(fill(rms(dry))) * RELIEF * 0.25, np.median(fill(rms(left[0]))), np.median(fill(rms(left[1])))))
    # numbers of single marks that the original keeps in the same buffers: same count, no strength
    T["doku/ayrintiharita.ts"] = "export const AYRINTI_RENK: number[] = %s;\nexport const AYRINTI_KAB: number[] = %s;\n" % (
        json.dumps([200, 300, 1, 0, 0.5, 1.4, 0, 0]), json.dumps([200, 300, 1, 0, 0.5, 1.4, 0, 0]))
    trust_eye = np.clip(blur(((m["lash"] > 1.6) & on & (seen > 0.5)).astype(float), 3) * 1.6 - 0.6, 0, 1)
    T["goz/cevre_tablo.ts"] = "export const CEVRE: { kutu: number[]; en: number[]; t: string[] }[] = %s;\n" % json.dumps(
        [eye_table(b, m["fine"][..., 0] * trust_eye, left, trust_eye) for b in EYE_BOX])
    calm = m["base"] + 0.4 * (m["pigment"] - m["base"])  # shadows inside the ear read as pigment
    T["doku/kulakharita.ts"] = "export const KULAK_EN = 2.6;\nexport const KULAK_ADAM: Record<string, [number, number[], ...string[]]> = %s;\n" % json.dumps(
        {s: ear_table(m["place"], calm, m["trust"], m["ear"], d) for s, d in (("L", 1), ("R", -1))})
    lip = np.exp(m["lip"])
    numbers = dict(melanin=mel, blood=blood, lip=[lip[1] / (4.7 * blood), lip[0] / (1.08 * mel)], rings=m["rings"], white=m["white"])
    return T, numbers
