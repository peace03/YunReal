"""Pore, furrow and gloss statistics of a new person, without the regional table of the original person.

usage: python -I skin_stats.py <gnm_head.npz> <mp_gnm.npz> <uv .npz> <refined .npz> <source.yhuman> <out person .npz> <out pool .npz>

Portraits do not resolve pores, so these are design values, not measurements: one row per region below, blended with weights that
come from the distance to landmarks of the reconstructed head. What is known from the literature only fixes the order: most openings
on the forehead, the widest visible ones on nose and forehead, few and small ones on East Asian skin, furrows of tens of um on
adult skin. Marks measured on the portraits (folds, strokes, colour) are kept. Everything the original drew for its own
person at four ages is emptied: `skin_constants`, the second parameter layer, blotch and dome shares per region.
"""
import os
import sys

import numpy as np
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "nobody_port")]
os.environ.setdefault("MV_CPU", "1")
import torch  # noqa: E402

import raster  # noqa: E402
import yrnb  # noqa: E402
from pack_gnm import Target  # noqa: E402

N = 512
# landmarks, reach in mm | openings per cm2, visible ones per cm2, their width and depth in mm | furrow spacing and depth in mm,
# directedness | gloss, oil film, share of light with openings, diffuse redness
REGIONS = {
    "rest": ((), 0, 120, 6, 0.14, 0.018, 0.50, 0.014, 1.30, 1.20, 0.10, 1.0, 0.00),
    "forehead": ((10, 151, 109, 338, 67, 297), 22, 290, 22, 0.17, 0.030, 0.50, 0.011, 1.80, 2.10, 0.62, 1.0, 0.02),
    "brow": ((8, 9), 9, 250, 24, 0.18, 0.030, 0.45, 0.017, 1.30, 1.80, 0.50, 1.0, 0.02),
    "bridge": ((6, 197, 195, 5), 9, 230, 32, 0.18, 0.032, 0.45, 0.010, 1.30, 2.00, 0.65, 1.0, 0.06),
    "tip": ((1, 4, 44, 274), 9, 220, 42, 0.22, 0.042, 0.40, 0.009, 1.00, 2.10, 0.75, 1.0, 0.10),
    "wing": ((48, 278, 64, 294), 7, 220, 40, 0.22, 0.042, 0.40, 0.010, 1.10, 1.70, 0.45, 1.0, 0.10),
    "inner_cheek": ((36, 266, 203, 423), 10, 200, 32, 0.20, 0.036, 0.55, 0.009, 1.70, 2.10, 0.58, 1.0, 0.08),
    "apple": ((50, 280, 117, 346), 14, 190, 18, 0.18, 0.028, 0.58, 0.010, 1.70, 2.30, 0.70, 1.0, 0.09),
    "cheek": ((187, 411, 213, 433, 147, 376), 20, 170, 12, 0.16, 0.024, 0.58, 0.008, 1.70, 1.80, 0.45, 1.0, 0.05),
    "lip_skin": ((164, 0, 37, 267, 18), 7, 200, 14, 0.15, 0.022, 0.45, 0.018, 1.40, 1.50, 0.30, 1.0, 0.02),
    "chin": ((199, 152, 175, 200), 13, 220, 22, 0.17, 0.028, 0.46, 0.017, 1.10, 1.70, 0.45, 1.0, 0.03),
    "lids": ((159, 145, 386, 374, 27, 257, 23, 253, 119, 348), 8, 70, 0, 0.10, 0.008, 0.45, 0.014, 1.60, 1.90, 0.50, 0.3, 0.00),
    "corner": ((33, 263, 130, 359), 8, 110, 4, 0.13, 0.016, 0.48, 0.016, 1.70, 1.60, 0.40, 0.7, 0.00),
}
SMOOTH = 0.7  # how much smoother skin with a full film is (design value)
DOME, DOME_STRETCH = 0.009, 1.9  # height (mm) and length against width of the islands between the furrows (design values)
RANGE = [([-1, -1, 0.5, 0.5], [1, 1, 1, 1], [2, 2, 2, 2]), ([0] * 4, [1] * 4, [0.7, 0.03, 300, 1]), ([0] * 4, [1, 0.5, 1, 0.5], [2.5, 2, 10, 2]),
         ([0] * 4, [1] * 4, [100, 0.5, 0.15, 1]), ([0, -1.5, 0, 0], [1] * 4, [3, 3, 3, 1]), ([0] * 4, [1] * 4, [2.4, 2, 1, 1]),
         ([0] * 4, [1] * 4, [4, 2, 4, 1]), ([0] * 4, [1] * 4, [8, 2, 1, 1])]  # how the shader unpacks the 8-bit copy


def half(a):
    return np.ascontiguousarray(a.astype(np.float16)).view(np.uint16)


def spread_out(a, on):
    """Values of the nearest covered texel everywhere else."""
    i = ndimage.distance_transform_edt(~on, return_distances=False, return_indices=True)
    return a[tuple(i)]


class Square:
    """Head in the texture square: place and first derivatives by texture millimetres."""

    def __init__(self, t, x):
        tri = np.concatenate([t.uv_quads[:, [0, 1, 2]], t.uv_quads[:, [0, 2, 3]]])
        p, q = 1e3 * x[t.weld[tri]], 400 * t.uv[tri]
        xy = torch.tensor(t.uv * N, dtype=torch.float32)
        hit = raster.rasterize(xy, torch.ones(len(xy), device=xy.device), torch.tensor(tri, device=xy.device), N, N).cpu().numpy().reshape(N, N)
        self.on = hit >= 0
        k = np.maximum(hit, 0)
        e, f = p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]
        a, b = q[:, 1] - q[:, 0], q[:, 2] - q[:, 0]
        det = a[:, 0] * b[:, 1] - a[:, 1] * b[:, 0]
        det = np.where(np.abs(det) < 1e-9, 1e-9, det)[:, None]
        du, dv = (e * b[:, 1:] - f * a[:, 1:]) / det, (f * a[:, :1] - e * b[:, :1]) / det
        m = np.stack([(du * du).sum(1), (du * dv).sum(1), (dv * dv).sum(1)], 1)
        # Square root of the 2 x 2 metric.
        s = np.sqrt(np.maximum(m[:, 0] * m[:, 2] - m[:, 1] ** 2, 1e-6))
        r = np.sqrt(m[:, 0] + m[:, 2] + 2 * s)
        root = np.stack([m[:, 0] + s, m[:, 1], m[:, 2] + s], 1) / r[:, None]
        w = self.on.astype(float)
        soft = lambda v, n: np.stack([ndimage.gaussian_filter(v[..., c] * w, n) for c in range(v.shape[-1])], -1) / np.maximum(ndimage.gaussian_filter(w, n), 1e-6)[..., None]  # noqa: E731
        self.metric = spread_out(soft(np.clip(root[k], -6, 6), 1.5), self.on)
        self.place = spread_out(p.mean(1)[k], self.on)


def regions(place, marks):
    w = [np.full(place.shape[:2], 0.02)]
    for name, (ids, reach, *_) in REGIONS.items():
        if ids:
            d2 = np.min([((place - marks[i]) ** 2).sum(-1) for i in ids], 0)
            w.append(np.exp(-d2 / (2 * (0.6 * reach) ** 2)))
    w = np.stack(w, -1)
    w /= w.sum(-1, keepdims=True)
    table = np.array([row[2:] for row in REGIONS.values()], float)
    return w @ table, w


def statistics(P, field, metric, cover):
    """Layers of `skin_fields` with the regional numbers replaced; `P` as floats."""
    P = P.copy()
    n, seen, width, depth, spacing, furrow, way, gloss, oil, share, red = np.moveaxis(field, -1, 0)
    gloss, oil = gloss * (1 - 0.9 * cover), oil * (1 - cover)  # the skin under the hair is in its shade: no shine between the strands
    lips = P[1, ..., 2] < 1  # no follicles: the lips and the inside of the mouth
    lip = ndimage.gaussian_filter(lips.astype(float), 0.8)
    mix = lambda a, b: a * (1 - lip) + b * lip  # noqa: E731
    P[0, ..., 2], P[0, ..., 3] = way, 1.15
    P[1, ..., 0], P[1, ..., 1], P[1, ..., 2] = spacing, mix(furrow, 0.012), mix(n, 0)
    fold = P[2, ..., 2] > 0.7  # measured folds carry a stiffness of their own
    plain = np.array([0.36, 0.002, 0.6, 0.08])
    P[2] = np.where(fold[..., None], P[2], plain)
    P[3, ..., 0], P[3, ..., 1], P[3, ..., 2] = mix(seen, 0), mix(width, 0.1), mix(depth, 0.01)
    P[4, ..., :3] = metric
    for k in (6, 7):
        P[k, ..., 0], P[k, ..., 1] = mix(gloss, 1.2), mix(oil, 0.25)
    P[5, ..., 1] = mix(1 - SMOOTH * np.minimum(oil, 1), 1)  # factor on the roughness: a film of oil and water fills the finest relief
    P[6, ..., 2], P[7, ..., 3] = 1, mix(share, 0)
    return P, red


def packed(P, tiles):
    """The 8-bit copy: eight tiles in the first 4 x 2 of a 4 x 4 sheet."""
    out = tiles.copy()
    n = out.shape[0] // 4
    for k, (low, power, size) in enumerate(RANGE):
        v = np.clip((P[k] - np.array(low)) / np.array(size), 0, 1) ** np.array(power)
        j, i = k // 4 * n, k % 4 * n
        keep = out[j:j + n, i:i + n, 3].copy()
        out[j:j + n, i:i + n] = np.round(255 * v)
        if k == 4:
            out[j:j + n, i:i + n, 3] = keep  # share of measured relief
    return out


def calm_domes(table):
    """The raised islands between the furrows: 256 x 256 places with a place in mm (3 floats), then height, strength, stretch, tilt and four
    numbers round the nose as bytes. The source holds what was measured on a man of 58 by regions with hard borders; that relief reads
    as leather. A new person gets one low height and longer islands, and the other numbers without the borders."""
    t = np.ascontiguousarray(table).copy()
    b = t.reshape(256, 256, -1).view(np.uint8).reshape(256, 256, -1)
    on = b[..., 13] > 0
    share = np.maximum(ndimage.gaussian_filter(on.astype(float), 5), 1e-3)
    for c in range(12, 20):
        soft = ndimage.gaussian_filter(b[..., c] * on.astype(float), 5) / share
        b[..., c] = np.where(on, np.round(soft), b[..., c])
    b[..., 12] = np.where(on, round(255 * DOME / 0.12), b[..., 12])
    b[..., 14] = np.where(on, round(255 * DOME_STRETCH / 3.0), b[..., 14])
    return t


LID_EDGE = (159, 145, 386, 374, 33, 263, 133, 362, 158, 385, 153, 380, 161, 388, 163, 390)


def calm_lids(C, G, place, marks):
    """Colour of the skin round the eyes without its finest part. It was read from the portraits over another head: a fold or a lash
    that was a millimetre off left red and brown patches on the lids. The generator adds layer 4 to a grid with steps of 4 mm, so the
    sum has to become smooth: smoothing the layer alone leaves the patches of the grid that it used to cancel."""
    at = (np.arange(N) + 0.5) / N * G.shape[1] - 0.5
    coarse = [ndimage.map_coordinates(G[0, ..., c], np.meshgrid(at, at, indexing="ij"), order=3, mode="nearest", prefilter=False) for c in (0, 1)]
    far = np.sqrt(np.min([((place - marks[i]) ** 2).sum(-1) for i in LID_EDGE], 0))
    near = np.clip((17 - far) / 6, 0, 1)
    skin = (C[1, ..., 1] < 0.03).astype(float)  # not the lining behind the lids
    for layer, c in ((1, 0), (1, 1), (4, 0), (4, 1)):
        whole = C[layer, ..., c] + (coarse[c] if layer == 4 else 0)
        soft = ndimage.gaussian_filter(whole * skin, 9) / np.maximum(ndimage.gaussian_filter(skin, 9), 1e-3)
        if (layer, c) == (4, 1):  # redness: what a blur of 7 mm leaves is still a patch. The skin 18 to 28 mm away gives the level; lids are thinner.
            soft = 0.25 * soft + 0.75 * (np.median(whole[(far > 18) & (far < 28) & (skin > 0)]) + 0.08)
        C[layer, ..., c] += near * skin * (soft - whole)
    print("skin round the eyes smoothed: %.1f %% of the square" % (100 * (near * skin > 0.5).mean()))


def calm_iris(colour, height):
    """Iris maps without crypts: the portrait shows an even dark brown one. Deep pits are filled from the same ring around them."""
    c, h = colour.astype(float), height.view(np.float16).astype(float)

    def level(a):  # usual value of a ring (rows: radius, columns: angle)
        b = np.pad(a, ((0, 0), (40, 40)), mode="wrap")[::2, ::2]
        b = ndimage.percentile_filter(b, 55, size=(5, 31), mode="nearest")
        return ndimage.uniform_filter(np.kron(b, np.ones((2, 2))), 9, mode="nearest")[:, 40:-40]

    light = c[..., :3].sum(-1)
    for k in range(len(c)):
        pit = ndimage.gaussian_filter(np.clip((0.88 - light[k] / np.maximum(level(light[k]), 1)) / 0.15, 0, 1), 1.5, mode=("nearest", "wrap"))
        pit = np.clip(2.5 * pit, 0, 1)[..., None]
        ring = np.stack([level(c[k, ..., i]) for i in range(3)], -1)
        c[k, ..., :3] = c[k, ..., :3] * (1 - pit) + ring * pit
        h[k] = h[k] * (1 - pit) + level(h[k, ..., 0])[..., None] * pit
        print("iris %d: %.1f %% of the map filled" % (k, 100 * (pit > 0.5).mean()))
    return np.round(c).clip(0, 255).astype(colour.dtype), half(h)


def main(model, landmarks, uv, refined, source, out, out_pool):
    t = Target(model, uv)
    d = np.load(refined)
    x = t.place(d["x"].astype(float))
    lm = np.load(landmarks)
    v0 = t.place(d["x0"].astype(float)) * 1e3
    number = np.full(len(t.head.v), 0)
    number[t.head.skin_ids] = np.arange(len(t.head.skin_ids))
    marks = (v0[number[lm["ids"]]] * lm["bary"][..., None]).sum(1)
    s = yrnb.read(source)
    P = s["skin_fields"].view(np.float16).astype(float)
    own = Square(t, x)
    field, w = regions(own.place, marks)
    P1, red = statistics(P, field, own.metric, s["hair_shadow"][0, ::2, ::2, 0] / 255)
    layers = s["param_layers"].copy()
    old = packed(P, layers[0])
    tile = 1024
    err = np.abs(old[:tile].astype(int) - layers[0][:tile]).max((0, 1))
    print("8-bit copy rebuilt from the old fields: largest difference", err)
    assert err.max() <= 2, "another layout of the parameter sheet"
    layers[0], layers[1] = packed(P1, layers[0]), 128  # the second sheet holds differences between ages: none
    G = s["learned_grids"].view(np.float16).astype(float)
    at = (np.arange(G.shape[1]) + 0.5) / G.shape[1] * N - 0.5
    small = lambda a: ndimage.map_coordinates(ndimage.gaussian_filter(a, 2), np.meshgrid(at, at, indexing="ij"), order=1, mode="nearest")  # noqa: E731
    G[3, ..., 2] = small(red)
    C = s["skin_colour_fields"].view(np.float16).astype(float)
    C[2, ..., 1], C[2, ..., 2], C[2, ..., 3] = 0, 0.6, 0.25  # freckles, blotches, domes: the same everywhere
    C[4, ..., 2] = 0  # weight of the coarse lumps and brown marks the generator keeps for ears: they are skin like the rest
    calm_lids(C, G, own.place, marks)
    C[3, ..., :3] = own.place  # where the noise is taken
    iris, relief = calm_iris(s["iris_colour"], s["iris_height"])
    np.savez(out, iris_colour=iris, iris_height=relief, skin_fields=half(P1), param_layers=layers, learned_grids=half(G), skin_colour_fields=half(C),
             dome_table=calm_domes(s["dome_table"]), skin_constants=np.zeros_like(s["skin_constants"]))
    # Cells of the pool: the same regions on the mean head, no folds, no direction measured on anybody.
    mean = t.place(t.head.v[t.head.skin_ids] * float(d["scale"]))
    for level in t.shape:
        mean = level.carry(mean)
    base = Square(t, mean)
    Q = P1[:5].copy()
    Q[2] = [0.36, 0.002, 0.6, 0.08]
    Q[4, ..., :3], Q[4, ..., 3] = base.metric, np.where(P[4, ..., 3] < 0, -1, 1)
    np.savez(out_pool, cell_fields=half(Q))
    print("regions (share of the covered square):", {k: round(float(w[own.on][:, i].mean()), 3) for i, k in enumerate(REGIONS)})
    print("texture metric, new against old person: median ratio %.3f %.3f" % tuple(np.median((own.metric / P[4, ..., :3])[own.on & (P[4, ..., 3] > 0)][:, [0, 2]], 0)))


if __name__ == "__main__":
    main(*sys.argv[1:8])
