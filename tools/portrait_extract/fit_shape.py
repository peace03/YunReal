"""Moves the neutral control mesh until it agrees with portraits of one person: landmarks, outline against the backdrop, surface normals
(DAViD, optional), a few marked ear points. The result is a displacement of the vertices of subdivision level 1 and, along the normal, of level 2.
usage: python fit_shape.py <shape folder> <landmark map .npz> <face_landmarker.task> <views.json> <out .npz> [picture .png]
views.json: {"eye_distance_mm": 60.5, "hair_mm": {"top": 9, "side": 5}, "views": [{"name", "image", "weight", "normals" (.npy or null),
"points": {"k_sa_L": [x, y], ...}, "marks": {"delik/d1/2/L": [x, y], ...}, "lines": {"goz/C/1-9/L": [[x, y], ...], ...}}]}, all paths local.
"marks" pull one control vertex to a picture place, "lines" pull a chain of ring vertices onto a drawn line (lid edges, lid fold). Portraits and results stay on this computer."""
from __future__ import annotations

import json
import sys
import time

import numpy as np
from PIL import Image
from scipy import ndimage, sparse
from scipy.optimize import least_squares
from scipy.sparse.linalg import splu
from scipy.spatial.transform import Rotation

from head_mesh import Camera, Shape, clay, quad_normals, raster, smooth, tri_normals, unit
from landmark_map import colours, detect, detector, picture

BROWS = [70, 63, 105, 66, 107, 46, 53, 52, 65, 55, 300, 293, 334, 296, 336, 276, 283, 282, 295, 285]
OVAL = [10, 338, 297, 332, 284, 251, 389, 356, 454, 323, 361, 288, 397, 365, 379, 378, 400, 377, 152, 148, 176, 149, 150, 136, 172, 58, 132, 93, 234,
        127, 162, 21, 54, 103, 67, 109]
LIDS = [33, 246, 161, 160, 159, 158, 157, 173, 133, 155, 154, 153, 145, 144, 163, 7, 263, 466, 388, 387, 386, 385, 384, 398, 362, 382, 381, 380, 374, 373,
        390, 249]
LIPS = [61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 185, 40, 39, 37, 0, 267, 269, 270, 409, 78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 191,
        80, 81, 82, 13, 312, 311, 310, 415]
R_EYE = 12.0


def operator(level):
    """Sparse matrix of one Catmull-Clark step (same rules as cage.Level.carry)."""
    n, m, F, q, a, b = level.n, level.m, level.F, level.q, level.a, level.b
    fi = np.repeat(np.arange(F), 4)
    face = sparse.csr_matrix((np.full(4 * F, 0.25), (fi, q.ravel())), (F, n))
    e = np.arange(m)
    pair = sparse.csr_matrix((np.ones(2 * m), (np.r_[e, e], np.r_[a, b])), (m, n))
    second = level.f1 >= 0
    near = 4 * sparse.csr_matrix((np.ones(m + second.sum()), (np.r_[e, e[second]], np.r_[level.f0, level.f1[second]])), (m, F)) @ face
    t = np.minimum(1, level.s)
    edge = sparse.diags(0.375 + 0.125 * t) @ pair + sparse.diags((1 - t) / 16) @ (near - 2 * pair)
    K = sparse.csr_matrix((np.ones(2 * m), (np.r_[a, b], np.r_[b, a])), (n, n))
    w = (level.s > 0).astype(float)
    Z = sparse.csr_matrix((np.r_[w, w], (np.r_[a, b], np.r_[b, a])), (n, n))
    C = sparse.csr_matrix((np.ones(4 * F), (q.ravel(), np.roll(q, -2, 1).ravel())), (n, n))
    k = np.maximum(np.bincount(np.r_[a, b], minlength=n), 1).astype(float)
    sn = np.bincount(np.r_[a, b], np.r_[w, w], minlength=n)
    ss = np.bincount(np.r_[a, b], np.r_[level.s, level.s], minlength=n)
    r = np.where(sn >= 2, np.minimum(1, ss / np.maximum(sn, 1)), 0)
    soft = sparse.diags(1 - 7 / (4 * k)) + sparse.diags(1.5 / k ** 2) @ K + sparse.diags(0.25 / k ** 2) @ C
    two = (sn == 2).astype(float)
    crease = sparse.diags(1 - 0.25 * two) + sparse.diags(0.125 * two) @ Z
    return sparse.vstack([sparse.diags(1 - r) @ soft + sparse.diags(r) @ crease, edge, face]).tocsr()


def edges(q):
    e = np.sort(np.concatenate([q[:, [k, (k + 1) % 4]] for k in range(4)]), 1)
    return np.unique(e, axis=0)


def backdrop(a):
    """Plain grey backdrop: neither skin nor hair, connected to the upper corners."""
    g = ndimage.gaussian_filter(a.astype(float), (1.2, 1.2, 0))
    lum, chroma = g.mean(2), g.max(2) - g.min(2)
    m = (lum > 40) & (lum < 105) & (chroma < 24)
    m = ndimage.binary_opening(m, iterations=2)
    lab, _ = ndimage.label(m)
    keep = np.unique(np.r_[lab[5, 5:60], lab[5, -60:-5], lab[a.shape[0] // 2, 5:30], lab[a.shape[0] // 2, -30:-5]])
    return ndimage.binary_closing(np.isin(lab, keep[keep > 0]), iterations=3)


class View:
    def __init__(self, d, detector_, f_ratio):
        self.name, self.weight = d["name"], d.get("weight", 1.0)
        im = Image.open(d["image"]).convert("RGB")
        self.scale = 1024 / im.width
        self.image = np.asarray(im.resize((1024, round(im.height * self.scale)), 3))
        full = detect(detector_, np.asarray(im), (0, 150, 300))
        self.marks = full[:, :2] * self.scale
        self.points, self.marked, self.lines = ({k: np.array(v, float) * self.scale for k, v in d.get(key, {}).items()} for key in ("points", "marks", "lines"))
        h, w = self.image.shape[:2]
        self.cam = Camera(np.eye(3), [0, 0, 1500], f_ratio * w, (w / 2, h / 2), (w, h))
        self.bg = backdrop(self.image)
        g = ndimage.gaussian_filter(self.bg.astype(float), 2.5)
        self.bg_slope = np.stack([np.gradient(g, axis=1), np.gradient(g, axis=0)])
        self.bias = np.zeros((478, 2))
        self.normals = None
        if d.get("normals"):
            n = np.load(d["normals"])
            s = n.shape[1] / w
            self.normals = unit(np.stack([ndimage.zoom(ndimage.gaussian_filter(n[..., k], 0.4 / 1 * s), 1 / s, order=1)[:h, :w] for k in range(3)], -1))
        g = ndimage.gaussian_filter(self.image.astype(float).mean(2), 0.8)
        self.dark = ndimage.binary_dilation(g < 62, iterations=2)

    def pose(self, X, target, w):
        """Rigid pose from 3D points and their picture places."""
        c = self.cam
        if self.cam.R[0, 0] == 1:  # first call: try several turns
            starts = [Camera.look(y, 0, c.f, c.size) for y in (0, -45, -70, 45, 70)]
        else:
            starts = [c]
        best = None
        for s in starts:
            r0 = np.r_[Rotation.from_matrix(s.R).as_rotvec(), s.t / 100]

            def res(p):
                k = Camera(Rotation.from_rotvec(p[:3]).as_matrix(), p[3:] * 100, c.f, c.c, c.size)
                return ((k.project(X)[0] - target) * w[:, None]).ravel()
            o = least_squares(res, r0, loss="soft_l1", f_scale=3.0)
            if best is None or o.cost < best.cost:
                best = o
        p = best.x
        self.cam = Camera(Rotation.from_rotvec(p[:3]).as_matrix(), p[3:] * 100, c.f, c.c, c.size)


def project_rows(cam, X):
    """d(picture)/dX for points: (n, 2, 3)."""
    p = X @ cam.R.T + cam.t
    uv = p[:, :2] / p[:, 2:]
    return cam.f / p[:, 2][:, None, None] * (cam.R[None, :2] - uv[:, :, None] * cam.R[None, 2:])


def rows(points, coef, n3):
    """Residual rows on level-3 vertices: points (r, k) vertex numbers, coef (r, k, 3)."""
    r, k = points.shape
    return sparse.csr_matrix((coef.ravel(), (np.repeat(np.arange(r), 3 * k), (points[..., None] * 3 + np.arange(3)).ravel())), (r, 3 * n3))


def ring_chain(shape, name):
    """Level-3 vertices along "part/ring/first-last/side" of the control mesh, in order."""
    head, span, side = name.rsplit("/", 2)
    first, last = map(int, span.split("-"))
    chain = [shape.names.index(f"{head}/{i}/{side}") for i in range(first, last + 1)]
    for level in shape.levels:
        edge = {(a, b): level.n + k for k, (a, b) in enumerate(zip(level.a.tolist(), level.b.tolist()))}
        finer = [chain[0]]
        for a, b in zip(chain, chain[1:]):
            finer += [edge[(a, b)] if (a, b) in edge else edge[(b, a)], b]
        chain = finer
    return np.array(chain)


def to_line(points, line):
    """Offset from each point to the nearest place of a polyline, and the unit normal there."""
    a, d = line[:-1], np.diff(line, axis=0)
    t = np.clip(((points[:, None] - a) * d).sum(2) / (d ** 2).sum(1), 0, 1)
    off = a + t[..., None] * d - points[:, None]
    k = (off ** 2).sum(2).argmin(1)
    r = np.arange(len(points))
    normal = unit(np.stack([-d[k, 1], d[k, 0]], 1))
    return off[r, k], normal


def contour_vertices(X, tris, n, cam, hit_depth):
    """Points of the occluding contour: (triangle corner pairs, weight), picture place, outward picture normal, visible."""
    s = (n * (cam.eye - X)).sum(1)
    side = s[tris] > 0
    mixed = side.any(1) & ~side.all(1)
    T, S = tris[mixed], s[tris[mixed]]
    odd = np.where((S > 0).sum(1) == 1, (S > 0).argmax(1), (S < 0).argmax(1))
    r = np.arange(len(T))
    a, b = T[r, odd], T[r, (odd + 1) % 3]
    w = s[a] / (s[a] - s[b])
    P = X[a] * (1 - w)[:, None] + X[b] * w[:, None]
    uv, z = cam.project(P)
    nn = unit(n[a] * (1 - w)[:, None] + n[b] * w[:, None]) @ cam.R.T
    i = np.floor(uv).astype(int)
    ok = (i > 2).all(1) & (i[:, 0] < cam.size[0] - 3) & (i[:, 1] < cam.size[1] - 3)
    near = np.full(len(T), 1e9)
    near[ok] = np.min([hit_depth[i[ok, 1] + y, i[ok, 0] + x] for x in (-2, 0, 2) for y in (-2, 0, 2)], 0)
    o = np.floor(uv + 3.5 * unit(nn[:, :2])).astype(int)  # just outside there must be nothing of the head
    free = (o >= 0).all(1) & (o[:, 0] < cam.size[0]) & (o[:, 1] < cam.size[1])
    free[free] = hit_depth[o[free, 1], o[free, 0]] > 1e8
    return np.stack([a, b], 1), w, uv, unit(nn[:, :2]), ok & free & (z < near + 6)


def relief(X, shape, views, E, carry, zone, opt, balls):
    """Second step: a shift of the level-2 vertices along the surface normal, from the normals of all pictures together."""
    n2 = len(zone)
    X2 = X[:n2]
    n = tri_normals(X, shape.tris)[:n2]
    W = sum(v.weight * v.wn for v in views if v.normals is not None) + 1e-9
    nt = sum((v.weight * v.wn)[:, None] * v.nt for v in views if v.normals is not None)
    nt = unit(nt + 1e-9 * n)
    W = np.minimum(W, 1.0) * zone
    a, b = E.T
    le = np.linalg.norm(X2[a] - X2[b], axis=1)
    t = unit(nt[a] + nt[b])
    we = np.sqrt(np.minimum(W[a], W[b])) / np.sqrt(np.maximum(le, 0.4))
    r = np.arange(len(E))
    # t . (Xb + hb nb - Xa - ha na) = 0
    A = sparse.csr_matrix((np.r_[-(t * n[a]).sum(1), (t * n[b]).sum(1)], (np.r_[r, r], np.r_[a, b])), (len(E), n2))
    rhs = -((X2[b] - X2[a]) * t).sum(1)
    c = 1 / np.maximum(le, 0.4)
    D = sparse.csr_matrix((np.repeat([-1.0, 1.0], len(E)), (np.r_[r, r], np.r_[a, b])), (len(E), n2))
    area = np.asarray(abs(D).T @ le).ravel() / 2
    lap = sparse.diags(1 / np.maximum(area, 0.3)) @ (D.T @ sparse.diags(c) @ D)
    keep = opt.get("relief_keep", 0.06) + 3 * (1 - zone)
    bend = opt.get("relief_bend", 0.35)
    M = sparse.vstack([sparse.diags(we) @ A, bend * lap, sparse.diags(keep)]).tocsr()
    b_ = np.r_[we * rhs, np.zeros(2 * n2)]
    push, want = np.zeros(n2), np.zeros(n2)
    for _ in range(4):  # the skin stays clear of the eyeballs
        N = (M.T @ M + sparse.diags(push)).tocsc()
        h = splu(N, permc_spec="MMD_AT_PLUS_A", options=dict(SymmetricMode=True), diag_pivot_thresh=0.0).solve(M.T @ b_ + push * want)
        h = np.clip(h, -4, 4)
        for c, v_, low in balls:
            v2 = v_ < n2
            v_, low = v_[v2], low[v2]
            u = X2[v_] + h[v_, None] * n[v_] - c
            dist = np.linalg.norm(u, axis=1)
            slope = (u * n[v_]).sum(1) / dist
            bad = (dist < low) & (slope > 0.3)
            push[v_[bad]] = 200
            want[v_[bad]] = h[v_[bad]] + ((low - dist) / slope)[bad]
    before = np.degrees(np.arccos(np.clip((n * nt).sum(1), -1, 1)))
    Y = X + (carry @ h)[:, None] * tri_normals(X, shape.tris)
    after = np.degrees(np.arccos(np.clip((tri_normals(Y, shape.tris)[:n2] * nt).sum(1), -1, 1)))
    print("relief: normals %.1f -> %.1f degrees, shift p95 %.2f mm" % (np.average(before, weights=W), np.average(after, weights=W), np.quantile(np.abs(h[W > 0.3]), 0.95)))
    return h


def main():
    shape = Shape(sys.argv[1])
    lm = np.load(sys.argv[2])
    det = detector(sys.argv[3])
    cfg = json.load(open(sys.argv[4], encoding="utf-8"))
    opt = {"iterations": 13, "bend": 2.5, "stretch": 0.08, "symmetry": 0.03, "landmark": 1.0, "outline": 0.5, "normal": 1.6, "anchor": 0.004, "focal": 2.36, "stiff_start": 60.0, "reach": 9.0, "ease": 0.4, "wing_bend": 1.0, "wing_free": 0.4, "mark": 6.0, "line": 3.0, "slack": 0.35, "mark_symmetry": 1.5, "canal": 0.5,
           "scale": 1.0, **cfg.get("options", {})}
    views = [View(v, det, opt["focal"]) for v in cfg["views"]]
    ops = [operator(level) for level in shape.levels]
    P13 = (ops[2] @ ops[1]).tocsr()
    n1, n2, n3 = shape.count[1:]
    I3 = sparse.identity(3, format="csr")
    Pk = sparse.kron(P13, I3, format="csr")
    S = shape.template
    part, points = shape.part, shape.info["points"]
    socket = np.char.startswith(part, "goz/I") | np.isin(part, ["goz/B"])
    mouth = np.char.startswith(part, "agiz/b") | np.char.startswith(part, "agiz/g") | np.char.startswith(part, "agiz/i") | np.char.startswith(part, "delik/")
    inner = socket | mouth
    ear = np.char.startswith(part, "kulak")
    face = ~inner & ~ear & (S[:, 1] > -105) & (S[:, 2] > 10)
    scalp = ~ear & ((S[:, 1] > 78) | ((S[:, 2] < 5) & (S[:, 1] > -30)))
    eye_t = np.array([[32.4, 16.5, 74.5], [-32.4, 16.5, 74.5]])  # refined below from the template lids
    lid = np.char.startswith(part, "goz/F") | np.char.startswith(part, "goz/B") | np.char.startswith(part, "goz/I")
    lid_side = [np.nonzero(lid & (S[:, 0] > 0))[0], np.nonzero(lid & (S[:, 0] < 0))[0]]
    lid_far = [np.linalg.norm(S[k] - eye_t[i], axis=1) for i, k in enumerate(lid_side)]
    tri_v, tri_w = shape.tris[lm["tri"]], lm["weight"]
    iris = np.arange(468, 478)
    trust = np.where(lm["spread"] < 4, 1.0, 0.4)
    trust[iris] = 0
    trust[BROWS] *= 0.5
    trust[OVAL] *= 0.25
    trust[[10, 338, 297, 332, 284, 251, 21, 54, 103, 67, 109]] = 0  # under the hairline
    trust[LIDS] *= 2.0
    trust[LIPS] *= 1.5
    if any(v.lines for v in views):  # drawn lid lines replace the detector there
        trust[LIDS] = 0
    chains = {name: ring_chain(shape, name) for v in views for name in v.lines}
    colour = colours(shape)
    wings = lambda p: smooth(24, 18, np.abs(p[:, 0])) * smooth(-48, -42, p[:, 1]) * smooth(-10, -16, p[:, 1]) * smooth(80, 86, p[:, 2])  # noqa: E731
    if any(k.startswith("al_") for v in views for k in v.points):  # the detector reports average nostrils: marked points replace it there
        at = (S[tri_v] * tri_w[..., None]).sum(1)
        trust[(wings(at) > 0.2) & (np.abs(at[:, 0]) > 7)] = 0

    d1 = np.zeros((n1, 3))
    # one scale and shift for the whole head first: distance of the pupils in the front picture
    base = S.copy()
    front = views[0]
    ipd = np.linalg.norm(front.marks[468] - front.marks[473])
    iris_px = np.mean([np.linalg.norm(front.marks[a] - front.marks[b]) for a, b in ((469, 471), (470, 472), (474, 476), (475, 477))])
    print("pupil distance / iris width %.3f -> %.1f mm at an 11.7 mm iris" % (ipd / iris_px, 11.7 * ipd / iris_px))
    eyes = eye_t.copy()
    q1, q2 = shape.quads[1], shape.quads[2]
    E1, E2 = edges(q1), edges(q2)
    x1 = S[:n1]
    l1 = np.linalg.norm(x1[E1[:, 0]] - x1[E1[:, 1]], axis=1)
    D = sparse.csr_matrix((np.r_[-np.ones(len(E1)), np.ones(len(E1))], (np.r_[np.arange(len(E1))] .repeat(1).tolist() + np.arange(len(E1)).tolist(),
                                                                     np.r_[E1[:, 0], E1[:, 1]])), (len(E1), n1))
    c1 = 1 / np.maximum(l1, 0.6)
    area = np.asarray(abs(D).T @ l1).ravel() / 2
    Lap = sparse.diags(1 / np.maximum(area, 0.5)) @ (D.T @ sparse.diags(c1) @ D)  # about second derivative (1/mm)
    m1 = shape.mirror[1]
    flip = sparse.csr_matrix((np.ones(n1), (np.arange(n1), m1)), (n1, n1))
    Bend, Stretch = sparse.kron(Lap, I3), sparse.kron(sparse.diags(c1 * np.sqrt(np.maximum(l1, 1))) @ D, I3)
    Sym = sparse.kron(sparse.identity(n1), I3) - sparse.kron(flip, sparse.diags([-1.0, 1, 1]))
    y1, z1 = x1[:, 1], x1[:, 2]
    ears1, inner1 = ear[:n1], inner[:n1]
    seen = np.where(y1 < -150, 0.0, 1.0)
    anchor = np.where(y1 < -165, 0.5, np.where((z1 < -30) & (y1 < 40), 0.02, opt["anchor"]))
    bend_w = opt["bend"] * np.where(ears1, 6.0, np.where(inner1, 1.5, 1.0)) * (1 + 3 * (1 - seen)) * np.sqrt(np.maximum(area, 1))
    # detail where the mesh is fine: lids and lips may bend more
    fine = np.zeros(n1)
    for i in LIDS + LIPS:
        fine = np.maximum(fine, np.exp(-(np.linalg.norm(x1 - (S[tri_v[i]] * tri_w[i][:, None]).sum(0), axis=1) / 7) ** 2))
    bend_w *= 1 - opt["ease"] * fine
    bend_w *= 1 + opt["wing_bend"] * wings(x1)  # deep grooves around the nostrils: move as a whole
    near_mark = np.zeros(n1)  # marked rims may bend away from the template
    for name in {k for v in views for k in v.marked}:
        near_mark = np.maximum(near_mark, np.exp(-(np.linalg.norm(x1 - S[shape.names.index(name)], axis=1) / 4) ** 2))
    bend_w *= 1 - (1 - opt["slack"]) * near_mark

    # size of the whole head: with the pose of the front picture the pupils must be eye_distance_mm apart
    L = (S[tri_v] * tri_w[..., None]).sum(1)
    front.pose(L, front.marks, trust)
    size = cfg["eye_distance_mm"] / (ipd / front.cam.f * front.cam.project(eye_t + [0, 0, 11.0])[1].mean())
    print("size of the head against the template %.3f" % size)
    d0 = (size - 1) * x1
    d1 = d0.copy()
    # skin over the eyeball keeps the thickness of the template: the ball does not shrink with the head
    around = [np.nonzero((np.linalg.norm(S - eye_t[i], axis=1) < 27) & ~mouth & ~np.char.startswith(part, "goz/I"))[0] for i in (0, 1)]
    least = [np.minimum(np.linalg.norm(S[k] - eye_t[i], axis=1), 14.5) - 0.1 for i, k in enumerate(around)]
    eyes = eye_t * size
    for v in views:
        v.pose(L * size, v.marks, trust)
    eye_shift = np.zeros((2, 3))
    y2, z2 = S[:n2, 1], S[:n2, 2]
    # normals: the face up to the middle of the forehead, the throat with less weight
    normal_zone = np.where(face[:n2], smooth(76, 58, y2) * smooth(-112, -100, y2) * smooth(12, 30, z2), 0) + 0.25 * (~inner[:n2] & (y2 <= -95) & (y2 > -140) & ~face[:n2])
    fine_zone = np.where(face[:n2], smooth(76, 58, y2) * smooth(-108, -92, y2) * smooth(12, 34, z2), 0)
    normal_zone = normal_zone * (1 - opt["wing_free"] * wings(S[:n2]))
    fine_zone = fine_zone * (1 - opt["wing_free"] * wings(S[:n2]))
    lips = [np.unique(shape.weld[np.array(shape.info["curves"][k])]) for k in ("dudak_ust_ic", "dudak_alt_ic")]
    facing_lip = lips[1][np.linalg.norm(S[lips[0]][:, None] - S[lips[1]][None], axis=2).argmin(1)]
    pairs = np.stack([lips[0], facing_lip], 1)[lips[0] != facing_lip]  # the lips stay closed as in the template
    start = time.time()
    for it in range(opt["iterations"]):
        X = S + P13 @ d1
        n = tri_normals(X, shape.tris)
        A, B, info = [], [], []

        def add(M, target, weight):
            """Rows on level-3 displacement: M * (P d1) = target."""
            W = sparse.diags(weight)
            A.append(W @ M @ Pk)
            B.append(weight * target)
        progress = min(1.0, it / (0.6 * opt["iterations"]))
        L = (X[tri_v] * tri_w[..., None]).sum(1)
        nl = unit(n[tri_v].mean(1))
        for v in views:
            if it in (1, 4, 8):  # what the detector says about a picture of the present mesh in this very view
                img, _, _ = picture(shape, X, colour, v.cam, eyes + eye_shift)
                p = detect(det, img, (0, 150))
                if p is not None:
                    v.bias = np.clip(p[:, :2] - v.cam.project(L)[0], -25, 25)
                    v.synthetic = img
            facing = (nl * unit(v.cam.eye - L)).sum(1)
            use = trust * smooth(0.05, 0.35, facing)
            target = v.marks - v.bias
            if it < 10:
                sel = use > 0.02
                v.pose(L[sel], target[sel], use[sel])
            cam = v.cam
            uv, z = cam.project(X)
            mm = cam.f / np.median(z)  # px per mm
            sel = np.nonzero(use > 0.02)[0]
            e = cam.project(L[sel])[0] - target[sel]
            J = project_rows(cam, L[sel]) / mm
            r = np.linalg.norm(e, axis=1) / mm
            w = opt["landmark"] * v.weight * use[sel] / np.sqrt(1 + (r / 2.5) ** 2)
            for a in range(2):
                M = rows(tri_v[sel], J[:, a, None, :] * tri_w[sel][..., None], n3)
                add(M, np.asarray(M @ (X - S).ravel()) - e[:, a] / mm, w)
            info.append("%s lm %.2f" % (v.name, np.average(r, weights=use[sel])))
            hit, bary = raster(uv, z, shape.tris, cam.size)
            depth = np.where(hit >= 0, (z[shape.tris[np.maximum(hit, 0)]] * bary).sum(2), 1e9)
            # outline against the backdrop
            ab, wt, pos, nn, vis = contour_vertices(X, shape.tris, n, cam, depth)
            zone = ~inner[ab[:, 0]] & (S[ab[:, 0], 1] > -122)
            k = np.nonzero(vis & zone)[0]
            off = np.zeros(len(k))
            sc = scalp[ab[k, 0]]
            top = smooth(60, 110, S[ab[k, 0], 1])
            off[sc] = (cfg["hair_mm"]["side"] * (1 - top) + cfg["hair_mm"]["top"] * top)[sc]
            steps = np.arange(-30, 16.01, 0.25)
            q = pos[k][:, None] + nn[k][:, None] * (steps * mm)[None, :, None]
            val = ndimage.map_coordinates(v.bg.astype(float), [q[..., 1] - 0.5, q[..., 0] - 0.5], order=1, mode="nearest")
            cross = (val[:, :-1] < 0.5) & (val[:, 1:] >= 0.5)
            dist = np.where(cross, np.abs(steps[:-1] - off[:, None] + 0.12), 99)
            j = dist.argmin(1)
            ok = dist[np.arange(len(k)), j] < np.where(S[ab[k, 0], 1] < -75, 29, opt["reach"] + 5 * (1 - progress))
            at = q[np.arange(len(k)), j]
            g = np.stack([ndimage.map_coordinates(v.bg_slope[a], [at[:, 1] - 0.5, at[:, 0] - 0.5], order=1, mode="nearest") for a in (0, 1)], 1)
            ok &= (unit(g) * nn[k]).sum(1) > 0.6  # the edge in the picture runs the same way
            k, j, off = k[ok], j[ok], off[ok]
            gap = steps[j] + 0.12 - off  # + : the mesh has to grow
            JJ = (project_rows(cam, X[ab[k, 0]]) / mm * nn[k][:, :, None]).sum(1)
            M = rows(ab[k], JJ[:, None, :] * np.stack([1 - wt[k], wt[k]], 1)[..., None], n3)
            w = opt["outline"] * v.weight / np.sqrt(1 + (gap / 3) ** 2) * np.where(scalp[ab[k, 0]], 0.35, 1.0) * (0.3 + 0.7 * progress)
            add(M, np.asarray(M @ (X - S).ravel()) + gap, w * np.sqrt(np.minimum(1, 400 / max(len(k), 1))))
            info.append("outline %.2f" % np.abs(gap).mean())
            for name, t in v.points.items():
                i = shape.weld[points[name]]
                e = cam.project(X[i:i + 1])[0][0] - t
                J = project_rows(cam, X[i:i + 1]) / mm
                M = rows(np.array([[i], [i]]), J[0][:, None, :], n3)
                add(M, np.asarray(M @ (X - S).ravel()) - e / mm, np.full(2, 1.5 * v.weight))
            shift = np.zeros(2)
            if v is not front and v.marked:  # side pictures give the form of the marked rim, the front picture its place
                shift = np.median([t - uv[shape.names.index(k)] for k, t in v.marked.items()], 0)
            for name, t in v.marked.items():
                i = shape.names.index(name)
                M = rows(np.array([[i], [i]]), (project_rows(cam, X[i:i + 1]) / mm)[0][:, None, :], n3)
                add(M, np.asarray(M @ (X - S).ravel()) + (t - shift - uv[i]) / mm, np.full(2, opt["mark"] * v.weight * (0.3 + 0.7 * progress)))
            for name, line in v.lines.items():
                i = chains[name]
                gap, across = to_line(uv[i], line)
                slide = np.zeros_like(across)
                slide[[0, -1]] = unit(np.stack([across[[0, -1], 1], -across[[0, -1], 0]], 1))  # the ends of the chain also slide to the ends of the line
                ends = line[[0, -1]] - uv[i[[0, -1]]]
                J = project_rows(cam, X[i]) / mm
                M = rows(i[:, None], (J * across[:, :, None]).sum(1)[:, None, :], n3)
                add(M, np.asarray(M @ (X - S).ravel()) + (gap * across).sum(1) / mm, np.full(len(i), opt["line"] * v.weight * (0.3 + 0.7 * progress) / np.sqrt(len(i) / 10)))
                M = rows(i[[0, -1], None], (J[[0, -1]] * slide[[0, -1], :, None]).sum(1)[:, None, :], n3)
                add(M, np.asarray(M @ (X - S).ravel()) + (ends * slide[[0, -1]]).sum(1) / mm, np.full(2, opt["line"] * v.weight * progress))
            if v.lines:
                info.append("lines %.2f" % np.mean([np.linalg.norm(to_line(uv[chains[k]], line)[0], axis=1).mean() / mm for k, line in v.lines.items()]))
            # normals: edges of level 2 lie in the surface
            if v.normals is not None and it >= 2:
                X2, nq = X[:n2], n[:n2]
                f = (nq * unit(cam.eye - X2)).sum(1)
                pu, pz = uv[:n2], z[:n2]
                samp = lambda a: ndimage.map_coordinates(a, [pu[:, 1] - 0.5, pu[:, 0] - 0.5], order=1, mode="nearest")  # noqa: E731, B023
                zb = samp(np.where(depth > 1e8, 1e4, depth))
                vis = (pz < zb + 2.5) & ~inner[:n2]
                clear = 1 - samp(ndimage.gaussian_filter((v.dark | v.bg).astype(float), 1.0))
                wn = vis * normal_zone * smooth(0.12, 0.5, f) * smooth(0.6, 0.95, clear)
                eye_d = np.min([np.linalg.norm(X2 - (eyes + eye_shift)[s], axis=1) for s in (0, 1)], 0)
                wn = wn * smooth(12.2, 13.4, eye_d)
                nt = unit(np.stack([samp(v.normals[..., 0]), -samp(v.normals[..., 1]), -samp(v.normals[..., 2])], 1)) @ cam.R
                ang = np.degrees(np.arccos(np.clip((nq * nt).sum(1), -1, 1)))
                v.wn, v.nt = wn, nt
                wn = wn / (1 + (ang / 28) ** 2)
                a, b = E2.T
                we = np.minimum(wn[a], wn[b])
                h = np.nonzero(we > 0.05)[0]
                t = unit(nt[a[h]] + nt[b[h]])
                le = np.linalg.norm(X2[a[h]] - X2[b[h]], axis=1)
                M = rows(E2[h], np.stack([-t, t], 1), n3)
                add(M, -np.asarray(M @ S.ravel()), opt["normal"] * v.weight * progress * np.sqrt(we[h]) / np.sqrt(np.maximum(le, 0.5)) * 0.8)
                info.append("n %.1f" % np.average(ang, weights=wn + 1e-9))
        for a in range(3):
            shift = np.zeros((len(pairs), 2, 3))
            shift[:, 0, a], shift[:, 1, a] = 1, -1
            add(rows(pairs, shift, n3), np.zeros(len(pairs)), np.full(len(pairs), 3.0 / np.sqrt(len(pairs) / 20)))
        # eyes: centres follow the pupils of the front picture and the depth of the lids; the lids keep their distance to the ball
        fc = views[0].cam
        for s, (k, i) in enumerate(((473, 0), (468, 1))):
            c = eyes[s] + eye_shift[s]
            ring = np.char.startswith(part[lid_side[s]], "goz/F")
            u = X[lid_side[s]][ring] - c
            dist = np.linalg.norm(u, axis=1)
            c[2] += np.clip(((dist - lid_far[s][ring]) * u[:, 2] / dist).sum() / ((u[:, 2] / dist) ** 2).sum(), -2, 2)
            pc = fc.R @ (c + [0, 0, 11.0]) + fc.t
            want = (front.marks[k] - fc.c) / fc.f * pc[2]
            delta = fc.R.T @ np.r_[want - pc[:2], 0]
            eye_shift[s] = c + [delta[0], delta[1], 0] - eyes[s]
        for s in (0, 1):
            c = eyes[s] + eye_shift[s]
            v_ = lid_side[s]
            u = X[v_] - c
            dist = np.linalg.norm(u, axis=1)
            M = rows(v_[:, None], (u / dist[:, None])[:, None, :], n3)
            # template lids sit on a ball of the same size
            add(M, np.asarray(M @ (X - S).ravel()) - (dist - lid_far[s]), np.full(len(v_), 0.6 / np.sqrt(len(v_) / 60)))
            v_ = around[s]
            u = X[v_] - c
            dist = np.linalg.norm(u, axis=1)
            low = dist < least[s] + 0.3
            v_, u, dist, want = v_[low], u[low], dist[low], least[s][low]
            if len(v_):
                M = rows(v_[:, None], (u / dist[:, None])[:, None, :], n3)
                add(M, np.asarray(M @ (X - S).ravel()) - np.minimum(dist - want, 0), np.full(len(v_), 1.2) * np.where(dist < want, 1.0, 0.15) / np.sqrt(len(v_) / 100))
        stiff = opt["stiff_start"] ** (1 - progress)
        G = [sparse.vstack(A)]
        rhs = [np.concatenate(B)]
        G += [sparse.diags(np.repeat(bend_w * stiff, 3)) @ Bend, opt["stretch"] * Stretch, sparse.diags(np.repeat(opt["symmetry"] + opt["mark_symmetry"] * near_mark, 3)) @ Sym,
              sparse.diags(np.repeat(anchor, 3))]
        rhs += [G[k] @ d0.ravel() for k in range(1, 5)]
        M, r = sparse.vstack(G).tocsr(), np.concatenate(rhs)
        N = (M.T @ M + 1e-9 * sparse.identity(3 * n1)).tocsc()
        d1 = splu(N, permc_spec="MMD_AT_PLUS_A", options=dict(SymmetricMode=True), diag_pivot_thresh=0.0).solve(M.T @ r).reshape(-1, 3)
        print("%d (%.0f s)" % (it, time.time() - start), " | ".join(info), "| mean move %.2f mm" % np.linalg.norm(d1, axis=1).mean(), flush=True)
    if any(v.marked for v in views):  # the canals behind the nostrils follow the moved rims and stay inside the wings
        for sign in (1, -1):
            side = np.char.startswith(part[:n1], "delik/") & (sign * x1[:, 0] > 0)
            rim, canal = side & (part[:n1] == "delik/d1"), side & (part[:n1] != "delik/d1")
            axis = (x1 + d1)[rim].mean(0) + (x1[canal] - x1[rim].mean(0)) * [0, 1, 0]
            d1[canal] = axis + opt["canal"] * (x1[canal] - x1[rim].mean(0)) * [1, 0, 1] - x1[canal]
    h2 = relief(S + P13 @ d1, shape, views, E2, ops[2], fine_zone, opt, [(eyes[s] + eye_shift[s], around[s], least[s]) for s in (0, 1)])
    X = S + P13 @ d1
    X = X + (ops[2] @ h2)[:, None] * tri_normals(X, shape.tris)
    np.savez(sys.argv[5], d1=d1, h2=h2, eyes=eyes + eye_shift, cams=json.dumps({v.name: v.cam.to_json() for v in views}), X=X)
    if len(sys.argv) > 6:
        rowsets = []
        for v in views:
            c = clay(X, shape.tris, v.cam)
            img = v.image / 255.0
            k = c.sum(2, keepdims=True) > 0
            uv, _ = v.cam.project((X[tri_v] * tri_w[..., None]).sum(1))
            both = np.where(k, 0.5 * c + 0.5 * img, img)
            rowsets.append(np.concatenate([img, c, both], 1)[:, :])
        Image.fromarray((np.concatenate(rowsets) * 255).astype(np.uint8)).resize((1536, 512 * len(views))).save(sys.argv[6])


if __name__ == "__main__":
    main()
