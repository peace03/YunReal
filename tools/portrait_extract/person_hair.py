"""Hair and brows of a new person: hairline and brow density are read from the portraits, the rest of the grooming rules of Nobody (MIT) gets
plain numbers (no grey, no receding corners, no beard). The strands themselves are grown again by its generator, so nothing recorded is reused."""
import ast
import json
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage, optimize
from scipy.sparse import coo_matrix, csgraph
from scipy.spatial import cKDTree

from head_mesh import Camera, Shape, raster, smooth, tri_normals, unit
from skin_model import linear

GX, GY = np.arange(-90, 91, 6.0), np.arange(-12, 133, 6.0)  # grid of the hairline table, mm
S, V = np.linspace(-0.05, 1.05, 12), np.linspace(-9, 9, 10)  # grid of the brow table: along the brow, mm above its axis
DIGITS = "0123456789abcdefghijklmnopqrstuvwxyz"


def look(shape, X, normal, v, folder, cam):
    """Luminance of one picture at every vertex, NaN where it is not seen, the picture itself, its camera, colourfulness per vertex."""
    im = linear(np.asarray(Image.open(folder / v["image"]).convert("RGB")) / 255.0)
    s = im.shape[1] / cam.size[0]
    cam = cam.scaled(s)
    uv, z = cam.project(X)
    hit, b = raster(uv, z, shape.tris, cam.size)
    depth = np.where(hit >= 0, 1 / np.maximum((b / z[shape.tris[np.maximum(hit, 0)]]).sum(-1), 1e-9), 1e9)
    lum = im @ [0.2126, 0.7152, 0.0722]
    get = lambda a, o: ndimage.map_coordinates(a, [uv[:, 1] - 0.5, uv[:, 0] - 0.5], order=o, mode="nearest")  # noqa: E731
    c = (unit(cam.eye - X) * normal).sum(-1)
    seen = (c > 0.2) & (z < get(ndimage.minimum_filter(depth, 3), 0) + 3)
    soft = np.stack([get(ndimage.gaussian_filter(im[..., k], 1.4 * s), 1) for k in range(3)], -1)
    return np.where(seen, get(ndimage.gaussian_filter(lum, 1.4 * s), 1), np.nan), lum, cam, 1 - soft.min(-1) / np.maximum(soft.max(-1), 1e-6)


def hairline(shape, X, lum, colourful):
    """Millimetres in front of the hairline for every vertex (minus: inside the hair)."""
    ear = np.array([p.startswith("kulak") for p in shape.part])
    n, e = len(X), np.concatenate([shape.tris[:, [0, 1]], shape.tris[:, [1, 2]], shape.tris[:, [2, 0]]])
    link = coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), (n, n)).tocsr()
    link = ((link + link.T) > 0).astype(float)
    p = []
    for a, c in zip(lum, colourful):
        r = a / np.nanquantile(a[X[:, 2] > 40], 0.7)  # dark, or grey where short hair shines
        p.append(np.maximum(1 - smooth(0.10, 0.34, r), (1 - smooth(0.22, 0.42, c)) * (1 - smooth(0.5, 0.75, r))))
    p = np.stack(p)
    known = np.isfinite(p)
    w = known * np.array([1.0, 0.8, 0.6])[:, None]
    hair, k = (np.where(known, p, 0) * w).sum(0), w.sum(0)
    tree = cKDTree(X)
    other = tree.query(X * [-1, 1, 1])[1]  # places no picture shows take the other side of the head
    hair, k = np.where(k > 0.3, hair, hair[other]), np.where(k > 0.3, k, k[other])
    hair = np.where(k > 0, hair / np.maximum(k, 1e-6), (X[:, 1] > 0) | (X[:, 2] < -20))
    hair[ear | ((X[:, 1] < -25) & (X[:, 2] > -20))] = 0  # the shirt is dark as well
    grown = (hair > 0.5) & ~ear
    parts = csgraph.connected_components(link.multiply(grown[:, None]).multiply(grown[None, :]).tocsr(), directed=False)[1]
    grown &= parts == parts[np.argmax(X[:, 1])]  # drops brows, lashes, nostrils
    f = grown.astype(float)
    deg = np.asarray(link.sum(1)).ravel()
    for _ in range(12):
        f = 0.4 * f + 0.6 * (link @ f) / np.maximum(deg, 1)
    inside = f > 0.5
    cut = e[inside[e[:, 0]] != inside[e[:, 1]]]
    t = ((0.5 - f[cut[:, 0]]) / (f[cut[:, 1]] - f[cut[:, 0]]))[:, None]
    line = X[cut[:, 0]] * (1 - t) + X[cut[:, 1]] * t
    line = line[~(ear[cut[:, 0]] | ear[cut[:, 1]])]
    d = cKDTree(line).query(X)[0]
    print("hairline: middle y %.0f mm, temples z %.0f / %.0f mm" % (np.median(line[(np.abs(line[:, 0]) < 8) & (line[:, 2] > 40), 1]),
          *[np.median(line[(s * line[:, 0] > 40) & (np.abs(line[:, 1] - 50) < 6) & (line[:, 2] > 0), 2]) for s in (1, -1)]))
    return np.where(inside, -d, d)


def line_table(shape, X, ahead):
    """z minus the distance, on a grid of x and y: `z - table` is then the distance itself anywhere on the skin."""
    front = (X[:, 2] > 5) & ~np.array([p.startswith("kulak") or p.endswith("/ic") or p.startswith("goz/") for p in shape.part])
    P, z = X[front][:, :2], (X[:, 2] - ahead)[front]
    g = np.stack(np.meshgrid(GX, GY), -1).reshape(-1, 2)
    dist, at = cKDTree(P).query(g, 24)
    w = np.exp(-0.5 * (dist / np.maximum(3.0, dist[:, :1])) ** 2)
    return ((z[at] * w).sum(1) / w.sum(1)).reshape(len(GY), len(GX)).round(1)


def brow_axis(curve):
    """The axis of a brow as kil/kok.ts builds it from the curve of the mesh (m)."""
    n = curve / 1000
    while len(n) > 8 and abs(n[0, 0]) < 0.0175:
        n = n[1:]
    i = np.argmax(np.abs(n[:, 0]) > 0.025)
    n = n.copy()
    if i > 0:
        n[:i, 1] = np.maximum(n[:i, 1], n[i, 1] - 0.002)
    for _ in range(6):
        n[1:-1] = 0.5 * n[1:-1] + 0.25 * (n[:-2] + n[2:])
    return n * 1000


def brow_table(shape, X, normal, lum, cam, src):
    """Strands per cm2 of both brows, found so that strands of the length and flow of the generator give the darkness of the picture."""
    text = (src / "kil/kas.ts").read_text(encoding="utf-8")
    flow = np.array(json.loads("[" + text.split("export const AKI = [")[1].split("]")[0] + "]")).reshape(5, 12)
    down = lambda s: np.interp(s, [0, 0.14, 0.3, 0.6, 0.85, 1, 1.25], [1.6, 0.5, -0.6, -0.9, -0.7, 0, 2])  # noqa: E731  KAS.asagi
    length = np.array([5.6, 6.8, 8.2, 9.4, 10, 10.2, 10.2, 10, 9.7, 9.3, 8.8, 8]) * LENGTH
    out, picture = [], []
    fine_s, fine_v = np.linspace(-0.1, 1.1, 61), np.linspace(-12, 12, 49)
    for side in ("L", "R"):
        ax = brow_axis(X[shape.weld[np.array(shape.info["curves"][f"kas_{side}"])]])
        u = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(ax, axis=0), axis=1))])
        total = u[-1]
        tan = np.gradient(ax, u, axis=0)
        at = lambda s, a: np.stack([np.interp(s * total, u, a[:, k]) for k in range(3)], -1)  # noqa: E731
        near = cKDTree(X)
        ss, vv = np.meshgrid(fine_s, fine_v)
        c = at(ss, ax) + (at(ss, tan) * (np.where(ss < 0, ss, np.maximum(ss - 1, 0)) * total)[..., None])
        N = normal[near.query(c)[1]]
        up = unit(np.cross(N, at(ss, tan)))
        up *= np.where(up[..., 1:2] < 0, -1, 1)
        p = c + up * (vv - down(ss))[..., None]
        d, i = near.query(p, 6)
        w = 1 / (d + 0.3)
        p[..., 2] = (X[i][..., 2] * w).sum(-1) / w.sum(-1)  # back on the skin
        uv, _ = cam.project(p.reshape(-1, 3))
        l = ndimage.map_coordinates(ndimage.gaussian_filter(lum, 1.5), [uv[:, 1] - 0.5, uv[:, 0] - 0.5], order=1).reshape(ss.shape)
        skin = np.stack([np.interp(fine_v, fine_v[[0, 1, 2, -3, -2, -1]], l[[0, 1, 2, -3, -2, -1], k]) for k in range(len(fine_s))], 1)
        skin = ndimage.gaussian_filter(skin, (0, 3))
        cover = np.clip(1 - l / skin, 0, 0.93)
        cover = np.maximum(cover - 0.06, 0) * smooth(11.5, 9, np.abs(vv - 0.5))
        depth = -np.log(1 - cover)
        # forward model: a strand rooted in cell (s, v) lays its width along the flow
        A = np.zeros((ss.size, len(S) * len(V)))
        for j, v0 in enumerate(V):
            for i0, s0 in enumerate(S):
                a = np.radians(ndimage.map_coordinates(flow, [[np.clip(v0 / 4 + 2, 0, 4)], [i0]], order=1)[0])
                L, bend = length[i0], -46e-3
                for ds in np.linspace(-0.04, 0.04, 3):
                    for dv in (-0.7, 0.7):
                        for t in (np.arange(8) + 0.5) / 8:
                            b = a + bend * L * (t - 0.5) * 0.7
                            q, r = s0 + ds + np.cos(b) * L * t / total, v0 + dv + np.sin(b) * L * t
                            x, y = (q - fine_s[0]) / 0.02, (r - fine_v[0]) / 0.5
                            x0, y0 = int(np.floor(x)), int(np.floor(y))
                            if 0 <= x0 < len(fine_s) - 1 and 0 <= y0 < len(fine_v) - 1:
                                for dx in (0, 1):
                                    for dy in (0, 1):
                                        A[(y0 + dy) * len(fine_s) + x0 + dx, j * len(S) + i0] += abs(1 - dx - x + x0) * abs(1 - dy - y + y0) * L / 48
        cell = 0.1 * total * 2.0 / 100  # cm2 of a cell
        A *= WIDTH / (0.02 * total * 0.5) * cell  # strands/cm2 -> share of covered area
        order = np.arange(A.shape[1]).reshape(len(V), len(S))
        even = [np.eye(A.shape[1])[a] - np.eye(A.shape[1])[b] for a, b in zip(np.r_[order[:, 1:].ravel(), order[1:].ravel()], np.r_[order[:, :-1].ravel(), order[:-1].ravel()])]
        n = optimize.nnls(np.concatenate([A, 0.004 * np.array(even)]), np.concatenate([depth.ravel(), np.zeros(len(even))]))[0]
        got = 1 - np.exp(-(A @ n))
        print("brow %s: %.0f mm, darkness left %.3f of %.3f, most %.0f strands/cm2" % (side, total, np.sqrt(((got - cover.ravel()) ** 2).mean()), np.sqrt((cover ** 2).mean()), n.max()))
        out.append("".join(DIGITS[min(35, int(round(q / 10)))] for q in n))
        picture.append(np.concatenate([cover, got.reshape(cover.shape)])[::-1])
    return out, np.concatenate(picture, 1)


LENGTH, WIDTH = 0.8, 0.062  # brow strands against the lengths of kas.ts; mean width in mm


def write(tables, src, folder, cfg, fit, patch, picture=None):
    spec = json.loads(Path(cfg).read_text(encoding="utf-8"))
    shape, d = Shape(folder), np.load(fit)
    X, cams = d["X"], {k: Camera.from_json(v) for k, v in json.loads(str(d["cams"])).items()}
    normal = unit(tri_normals(X, shape.tris))
    seen = [look(shape, X, normal, v, Path(cfg).parent, cams[v["name"]]) for v in spec["views"]]
    ahead = hairline(shape, X, [s[0] for s in seen], [s[3] for s in seen])
    grid = line_table(shape, X, ahead)
    brows, pic = brow_table(shape, X, normal, seen[0][1], seen[0][2], src)
    if picture:
        Image.fromarray((np.clip(pic, 0, 1) * 255).astype("u1")).resize((pic.shape[1] * 8, pic.shape[0] * 4)).save(picture)
    top, side = spec["hair_mm"]["top"], spec["hair_mm"]["side"]

    yon = (src / "kil/yon.ts").read_text(encoding="utf-8").replace("\r\n", "\n")
    line = lambda start: next(v for v in yon.split("\n") if v.startswith(start))  # noqa: E731
    rows = ast.literal_eval(yon.split("export const SAC: number[][] = ")[1].split(";\n")[0])  # direction and lift of 25 places stay
    for r in rows:
        x, y, z = r[:3]
        up = float(np.clip((y - 60) / 45, 0, 1))
        r[7] = spec["hair_mm"].get("per_cm2", 260) if y > -30 else r[7]
        r[8] = 80
        r[9] = round((side + (top - side) * up) / (0.8 + 0.2 * up), 1) if y > -30 else r[9]
        r[10] = 0
        if y > 90:  # the generator shortens the top by a third
            r[9] = round(1.35 * r[9], 1)
        if z > 30 and y > 80:
            r[3:6] = [round(0.3 * x / 46, 2), -1, 0.35]
            r[6], r[9] = 12, round(1.5 * r[9], 1)  # a short fringe that lies forward and down
    ayva = ast.literal_eval(yon.split("export const AYVA: number[][] = ")[1].split(";\n")[0].replace("/* ense ve boynun arkası: silüette ince ışıklı saçak */", ""))
    for r in ayva:
        r[7], r[8], r[9] = round((0.15 if r[2] > 105 else 0.45) * r[7]), round(0.6 * r[8], 2), round(0.7 * r[9], 2)
    old_line = line("export const sacOnu = ")
    table = ("const CIZGI = %s;\nexport const sacOnu = (x: number, y: number, _sakal = false): number => { const u = Math.min(%d.999, Math.max(0, (x + 90) / 6)), v = Math.min(%d.999, Math.max(0, (y + 12) / 6)), "
             "i = Math.floor(u), j = Math.floor(v), a = u - i, b = v - j, k = j * %d + i; return (1 - b) * ((1 - a) * CIZGI[k] + a * CIZGI[k + 1]) + b * ((1 - a) * CIZGI[k + %d] + a * CIZGI[k + %d]); };"
             % (json.dumps(grid.ravel().tolist(), separators=(",", ":")), len(GX) - 2, len(GY) - 2, len(GX), len(GX), len(GX) + 1))
    between = lambda a, b: a + yon.split(a)[1].split(b)[0] + b  # noqa: E731
    patch(tables, "kil/yon.ts", [
        [between("export const SAC: number[][] = ", ";\n"), "export const SAC: number[][] = %s;\n" % json.dumps(rows)],
        [between("export const AYVA: number[][] = ", ";\n"), "export const AYVA: number[][] = %s;\n" % json.dumps(ayva)],
        [line("export const TON: number[][] = "), "export const TON: number[][] = [];"],
        [old_line, table],
        ["akS: 0.7,", "akS: 0,"], ["tepe: [0.34, 0.7]", "tepe: [1, 1]"], ["tepeN: [0.34, 1.4]", "tepeN: [1, 1]"],
        ["koyu: [0.5, 0.6], notr: [0.5, 0.7], ara: 0.4,", "koyu: [3.2, 0.5], notr: [2.4, 0.4], ara: 0,"],
        [line("export const KULAKDIP = "), "export const KULAKDIP: number[][] = [];"],  # holes he needed above his ears
        ["export const SOLYAN = { ak: -0.2, sari: 0, koyu: -0.18, ara: -0.4, pay: 0 }", "export const SOLYAN = { ak: 0, sari: 0, koyu: 0, ara: 0, pay: 0 }"],
        ["sakak: [0.8, 0.7, 0.35, 0.5]", "sakak: [3, 0.6, 1.8, 0.4]"], ["tuy: [0.3, 0.45, 0.1, 0.2], sakal", "tuy: [2.6, 0.6, 1.6, 0.4], sakal"], ["alin: [0.8, 0.9, 0.2, 0.3]", "alin: [3, 0.6, 2, 0.4]"],
        ["sol: [0.8, 1.22, 0.92]", "sol: [1, 1, 1]"], ["YANSAC = { sik: 1.55, cap: 0.75, boy: 0.8,", "YANSAC = { sik: 1.3, cap: 1, boy: 0.8,"],
        ["export const BOYUNTUY = { yog: [-140, 0, -120, 0.8, -90, 1, -60, 1, -40, 0.4, -20, 0], sik: 12,", "export const BOYUNTUY = { yog: [-140, 0, -120, 0.8, -90, 1, -60, 1, -40, 0.4, -20, 0], sik: 0,"],
        ["sayi: 110,", "sayi: 0,"], ["tek: { alt: 6, sik: 13,", "tek: { alt: 6, sik: 0,"],
        ["pigment: 0.35, sari: 0, koyu: 0.2, cap: 0.95,", "pigment: 1, sari: 1, koyu: 0, cap: 1,"], ["gri: [0.55, 0.1, 0.34, 0.03] }", "gri: [1, 0, 0, 0] }"], ["pay: [0.95, 0.25] }", "pay: [0, 0] }"], ["en: 9, pay: 0.55 }", "en: 9, pay: 0 }"],
        ["on: 10.5, en: 7, arka: 16, sik: 145,", "on: 10.5, en: 7, arka: 16, sik: 0,"], ["ONCU = { sik: 38, son: 6,", "ONCU = { sik: 8, son: 3,"],
        ["en: 9, sik: 60,", "en: 9, sik: 0,"], ["en: 11, sik: 42,", "en: 11, sik: 0,"], ["en: 9, pay: 0.8, /**", "en: 9, pay: 0, /**"], ["seyrek ama seçilir */ cap: 1.2 }", "seyrek ama seçilir */ cap: 1 }"],
        ["SINIR = { alin: [4, 16], tuy: [0.85, 22, 14], ince: 0.6, ak: 0.35 }", "SINIR = { alin: [1, 9], tuy: [0.5, 7, 7], ince: 0.7, ak: 0 }"],
        ["KIRPIKBOYA = [0.7, 0.55, 0.03, 0.08]", "KIRPIKBOYA = [1.1, 0.6, 0.1, 0.1]"],
        ["alt: [8, 18, 15], ak: [0.85, 0.18], cap: 0.84", "alt: [-30, 8, 4], ak: [1, 1], cap: 0.84"],
    ])
    patch(tables, "kil/kok.ts", [
        ["(or1 * ga + or2 * gauss()) * (1 + 3 * fr)", "(or1 * ga + or2 * gauss()) * (1 + 0 * fr)"], ["+ da + (t ? 0", "+ 0 * da + (t ? 0"],
        ["* (1 - 0.38 * fr)", "* (1 - 0.1 * fr)"], ["(alinda ? kis(0.55 + 0.8 * m, 0.7, 1)", "(alinda ? kis(0.55 + 0.8 * m, 0.95, 1)"],
        ["(SINIR.alin[1] * (1 - w) + 15 * w)", "(SINIR.alin[1] * (1 - w) + 6 * w)"],
        ["Math.abs(x) < 40 && y < 80 ? 0 :", "Math.abs(x) < 40 && y < 56 ? 0 :"],
        ["sacA[i * A + 7] += 0.6 * w;", ""],
        ["koyuluk *= (1 - 0.35 * gri) * (1 - 0.7 * onde * gri) *", "koyuluk *="], ["(1 - 0.2 * gri * onde)", "1"],
        ["onp = kis((y - 78) / 12, 0, 1)", "onp = 0 * kis((y - 78) / 12, 0, 1)"],  # the grey-tipped, thinned front of the 58-year-old
        ["koyu?: number[]): void => {\n    const a0 = 3 * U[3 * i], a1", "koyu?: number[]): void => { ak = 0;\n    const a0 = 3 * U[3 * i], a1"],
    ])
    patch(tables, "kil/deri.ts", [["=> 1 - 0.85 * Math.min(1, Math.max(0, (y - 90) / 10)) * Math.min(1, Math.max(0, (z - 8) / 20)) * (1 - yanlik(x));", "=> 1 - 0 * (x + y + z);"]])
    patch(tables, "kil/tutam.ts", [["ONDERI = { pay: 0.25,", "ONDERI = { pay: 1,"]])
    kas = (src / "kil/kas.ts").read_text(encoding="utf-8")
    old = kas.split("export const TABLO = '")[1].split("'")[0]
    patch(tables, "kil/kas.ts", [
        [old, old[:480] + "".join(brows) + old[720:]],
        ["(e ? 1.05 * kasSik(2, e, s, v) * obek58(p) * (s > 0.72 ? 0.8 : 1) : 0.82 * Math.max(kasSik(2, e, s, v), dis(s, v)) * obek(p))", "kasSik(2, e, s, v) * obek(p) + 0 * dis(s, v) * obek58(p)"],
        ["ACIK58 = [[0.05, 0.1], [0.1, 0.24]], AK58 = [[0.03, 0.03], [0.03, 0.06]]", "ACIK58 = [[0, 0], [0, 0]], AK58 = [[0, 0], [0, 0]]"],
        ["ana: [1.06, 85, 1.1, 0.9], gri: [0.98, 64, 0.5, 0.35]", "ana: [1.06, 72, 1.9, 0.8], gri: [0.98, 54, 1.4, 0.6]"],
        ["L = boyu(k.s) * (uc ? 1.14 : cb)", "L = %.2f * boyu(k.s) * (uc ? 1.14 : cb)" % LENGTH],
    ])
    return grid
