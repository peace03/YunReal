"""Phase J-3b: moves a garment's starting shape from the base body onto another body mesh (e.g. pack:body MHR).

1. The base garment is pulled onto the base body (position based sewing, numpy).
2. A cage of body sections (trunk, legs, arms) gives matching points on both bodies; radial basis functions
   carry the sewn garment along.
3. The pattern drafted for the new body takes that shape: every vertex looks up its place in the same panel.
4. Vertices closer to the skin than the offset (2-5 mm) move out along the body's distance field, and where cloth
   and skin normals disagree in the armpits, the crotch and under the belly the cloth is smoothed off the fold.
Rest lengths stay those of the new pattern: the engine sews and drapes from here instead of from flat panels."""
from __future__ import annotations

import numpy as np
from scipy.interpolate import RBFInterpolator
from scipy.spatial import ConvexHull, cKDTree

from body_measure import ARM, cut, read_character

RAYS = 16


class Body:
    """Surface samples with normals: signed distance = (p - nearest) . normal."""

    def __init__(self, path):
        v, vj, vw, names, jp, _, tris = read_character(path)
        self.v, self.tris = v.astype(float), tris
        self.j = dict(zip(names, jp))
        arm = np.array([any(k in n for k in ARM[1:]) for n in names])
        self.arm = (arm[vj] * vw).sum(1)
        head = np.array([n == "head" or n in ("jaw", "eye_l", "eye_r") for n in names])
        t = self.v[tris]
        face = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        n = np.zeros_like(self.v)
        for k in range(3):
            np.add.at(n, tris[:, k], face)
        # Vertices on a seam of the mesh share their position: one normal for all of them.
        _, same = np.unique(self.v.round(6), axis=0, return_inverse=True)
        same = same.ravel()
        total = np.zeros((same.max() + 1, 3))
        np.add.at(total, same, n)
        n = total[same] / np.maximum(np.linalg.norm(total[same], axis=1, keepdims=True), 1e-12)
        keep = (((head[vj] * vw).sum(1))[tris] < 0.5).all(1)
        w = np.array([[a, b, 2 - a - b] for a in range(3) for b in range(3 - a)], float) / 2
        self.p = np.einsum("kc,tcd->ktd", w, t[keep]).reshape(-1, 3)
        q = np.einsum("kc,tcd->ktd", w, n[tris[keep]]).reshape(-1, 3)
        self.n = q / np.maximum(np.linalg.norm(q, axis=1, keepdims=True), 1e-12)
        self.of_arm = np.einsum("kc,tc->kt", w, self.arm[tris[keep]]).ravel()
        self.tree = cKDTree(self.p)

    def distance(self, x):
        _, i = self.tree.query(x)
        return ((x - self.p[i]) * self.n[i]).sum(1), i


def ring(points, centre, u, w):
    """Where RAYS directions in the plane (u, w) leave the convex outline of a section."""
    q = np.stack([(points - centre) @ u, (points - centre) @ w], 1)
    h = q[ConvexHull(q).vertices]
    a, b = h, np.roll(h, -1, axis=0)
    out = []
    for t in np.arange(RAYS) * 2 * np.pi / RAYS:
        d = np.array([np.cos(t), np.sin(t)])
        e = b - a
        det = d[0] * -e[:, 1] + d[1] * e[:, 0]
        with np.errstate(divide="ignore", invalid="ignore"):
            r = (a[:, 0] * -e[:, 1] + a[:, 1] * e[:, 0]) / det
            s = (d[0] * a[:, 1] - d[1] * a[:, 0]) / det
        hit = r[(s >= -1e-9) & (s <= 1 + 1e-9) & (r > 0)]
        out.append(centre + (u * d[0] + w * d[1]) * (hit.max() if len(hit) else 0.0))
    return np.array(out)


def cage(body, measured):
    """Matching points of any humanoid: rings at the same landmarks, in the same order."""
    cm, extra = measured
    j, up, x, z = body.j, np.array([0.0, 1, 0]), np.array([1.0, 0, 0]), np.array([0, 0, 1.0])
    trunk = body.tris[(body.arm[body.tris] < 0.5).all(1)]
    base = (cm["height"] - cm["head_l"]) / 100
    crotch, waist = extra["crotch_height"] / 100, extra["waist_height"] / 100
    marks = [crotch + 0.01, waist - cm["hips_line"] / 100, waist, base - cm["vert_bust_line"] / 100, j["upperarm_l"][1] - cm["armscye_depth"] / 100, j["upperarm_l"][1]]
    marks = np.maximum.accumulate(np.array(marks) + 1e-4 * np.arange(6))
    out = []
    for y in np.interp(np.linspace(0, 5, 16), np.arange(6), marks):
        p = cut(body.v, trunk, np.array([0, y, 0]), up)
        out.append(ring(p, np.array([0, y, (p[:, 2].min() + p[:, 2].max()) / 2]), x, z))
    for side in ("l", "r"):
        s = 1 if side == "l" else -1
        ys = [crotch - 0.02, j[f"calf_{side}"][1], j[f"foot_{side}"][1] + 0.02]
        for y in np.interp(np.linspace(0, 2, 9), np.arange(3), ys):
            p = cut(body.v, trunk, np.array([0, y, 0]), up)
            p = p[p[:, 0] * s > 0]
            out.append(ring(p, np.array([(p[:, 0].min() + p[:, 0].max()) / 2, y, (p[:, 2].min() + p[:, 2].max()) / 2]), x * s, z))
        arms = body.tris[(body.arm[body.tris] > 0.5).all(1)]
        a, e, h = j[f"upperarm_{side}"], j[f"lowerarm_{side}"], j[f"hand_{side}"]
        for t in np.linspace(0.3, 1.8, 7):
            c, d = (a + (e - a) * t, e - a) if t <= 1 else (e + (h - e) * (t - 1), h - e)
            d = d / np.linalg.norm(d)
            u = np.cross(z, d)
            u /= np.linalg.norm(u)
            p = cut(body.v, arms, c, d)
            p = p[np.linalg.norm(p - c, axis=1) < 0.13]
            out.append(ring(p, p.mean(0), u, np.cross(d, u)))
    return np.concatenate(out + [np.array([j[n] for n in ("neck_01", "clavicle_l", "clavicle_r")])])


def links_of(mesh):
    q = np.array(mesh["quads"])
    e = np.concatenate([q[:, [0, 1]], q[:, [1, 2]], q[:, [2, 3]], q[:, [3, 0]], q[:, [0, 2]], q[:, [1, 3]]])
    e = np.unique(np.sort(e, axis=1), axis=0)
    uv = np.array(mesh["pattern_uv"])
    return e, np.linalg.norm(uv[e[:, 0]] - uv[e[:, 1]], axis=1)


def welds(mesh):
    n = len(mesh["positions"])
    root = np.arange(n)
    for _ in range(4):
        for a, b in mesh["seams"]:
            root[a] = root[b] = min(root[a], root[b])
    return np.unique(root, return_inverse=True)[1].ravel()


def push_out(body, x, offset):
    d, i = body.distance(x)
    return x + body.n[i] * np.maximum(offset - d, 0.0)[:, None]


def sew(mesh, body, rounds=700):
    """The panels pulled together over the body; positions per pattern vertex."""
    node = welds(mesh)
    count = np.bincount(node)[:, None]
    x = np.stack([np.bincount(node, c) for c in np.array(mesh["positions"]).T], 1) / count
    level = np.zeros(len(x), bool)
    level[node[np.array(mesh["reach_m"]) == 0]] = True
    e, rest = links_of(mesh)
    e = node[e]
    e, rest = e[e[:, 0] != e[:, 1]], rest[e[:, 0] != e[:, 1]]
    share = np.bincount(e.ravel(), minlength=len(x))[:, None]
    for it in range(rounds):
        d = x[e[:, 1]] - x[e[:, 0]]
        length = np.maximum(np.linalg.norm(d, axis=1), 1e-9)
        g = d * ((length - rest) / length * 0.5)[:, None]
        move = np.stack([np.bincount(e[:, 0], g[:, c], len(x)) - np.bincount(e[:, 1], g[:, c], len(x)) for c in range(3)], 1) * 1.8 / share
        size = np.linalg.norm(move, axis=1, keepdims=True)
        move *= np.minimum(1.0, 0.01 / np.maximum(size, 1e-9))
        move[level, 1] = 0.0
        x = x + move
        if it % 4 == 0 or it > rounds - 10:
            x = push_out(body, x, 0.004)
    return x[node]


def normals(mesh, node, x):
    q = np.array(mesh["quads"])
    f = np.cross(x[q[:, 2]] - x[q[:, 0]], x[q[:, 3]] - x[q[:, 1]])
    n = np.zeros((node.max() + 1, 3))
    for k in range(4):
        np.add.at(n, node[q[:, k]], f)
    return (n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12))[node]


def folds(body, extra, i, x):
    """Masks of the places where a push along the nearest normal goes wrong."""
    crotch, waist = extra["crotch_height"] / 100, extra["waist_height"] / 100
    a, n = body.of_arm[i], body.n[i]
    shoulder = body.j["upperarm_l"][1]
    return {"armpit": (np.abs(x[:, 0]) > 0.09) & (x[:, 1] < shoulder - 0.03) & (x[:, 1] > shoulder - 0.2) & (a > 0.1) & (a < 0.9),
            "crotch": (np.abs(x[:, 0]) < 0.05) & (np.abs(x[:, 1] - crotch) < 0.07),
            "belly": (x[:, 2] > extra["centre_z"] / 100) & (x[:, 1] > crotch + 0.05) & (x[:, 1] < waist + 0.05) & (n[:, 1] < -0.15) & (np.abs(x[:, 0]) < 0.2)}


def settle(mesh, body, extra, x, offset):
    """Offset push-out plus the normal check; returns positions and the report."""
    node = welds(mesh)
    e, _ = links_of(mesh)
    e = np.unique(np.sort(node[e], axis=1), axis=0)
    e = e[e[:, 0] != e[:, 1]]
    first = np.unique(node, return_index=True)[1]
    count = np.maximum(np.bincount(e.ravel(), minlength=len(first)), 1)[:, None]

    def state(x):
        d, i = body.distance(x)
        facing = (normals(mesh, node, x) * body.n[i]).sum(1)
        near = d < 0.03
        out = {}
        for k, m in folds(body, extra, i, x).items():
            m = m & near
            out[k] = {"vertices": int(m.sum()), "disagree": round(float((facing[m] < 0.3).mean()) if m.any() else 0.0, 4), "min_mm": round(float(d[m].min()) * 1000, 2) if m.any() else None}
        return d, facing, near, i, {"inside": round(float((d < 0).mean()), 4), "min_mm": round(float(d.min()) * 1000, 2), **out}

    d, facing, near, i, before = state(x)
    p = x[first]
    for _ in range(12):
        full = push_out(body, p, offset)[node]
        _, facing, near, i, _ = state(full)
        wrong = np.zeros(len(first), bool)
        for m in folds(body, extra, i, full).values():
            wrong[node[m & near & (facing < 0.3)]] = True
        p = full[first]
        if not wrong.any():
            break
        mean = np.stack([np.bincount(e[:, 0], p[e[:, 1], c], len(p)) + np.bincount(e[:, 1], p[e[:, 0], c], len(p)) for c in range(3)], 1) / count
        p[wrong] = 0.3 * p[wrong] + 0.7 * mean[wrong]
    for _ in range(4):
        p = push_out(body, p, offset)
    return p[node], {"before": before, "after": state(p[node])[4]}


def transfer(mesh, base_mesh, base_path, base_measured, path, measured, offset_m=0.003):
    """Replaces mesh["positions"] by the base garment's sewn shape carried onto the body at `path`."""
    old, new = Body(base_path), Body(path)
    a, b = cage(old, base_measured), cage(new, measured)
    warp = RBFInterpolator(a, b - a, kernel="linear", smoothing=1e-4, degree=1)
    shape = sew(base_mesh, old)
    shape = shape + warp(shape)
    uv, uv0 = np.array(mesh["pattern_uv"]), np.array(base_mesh["pattern_uv"])
    x = np.array(mesh["positions"])
    kept = x.copy()
    panels = {r["name"]: r for r in base_mesh["panels"]}
    unit = lambda q: (q - q.min(0)) / np.maximum(np.ptp(q, axis=0), 1e-9)
    for r in mesh["panels"]:
        r0 = panels[r["name"]]
        to = slice(r["first_vertex"], r["first_vertex"] + r["vertex_count"])
        at = slice(r0["first_vertex"], r0["first_vertex"] + r0["vertex_count"])
        d, i = cKDTree(unit(uv0[at])).query(unit(uv[to]), 4)
        w = 1 / np.maximum(d, 1e-6) ** 2
        x[to] = (shape[at][i] * w[..., None]).sum(1) / w.sum(1, keepdims=True)
    node = welds(mesh)
    x = (np.stack([np.bincount(node, c) for c in x.T], 1) / np.bincount(node)[:, None])[node]
    x, report = settle(mesh, new, measured[1], x, offset_m)
    fixed = np.array(mesh["reach_m"]) == 0  # the waist line keeps the height it was drafted for
    x[fixed, 1] = kept[fixed, 1]
    mesh["positions"] = np.round(x, 5).tolist()
    report["offset_mm"] = offset_m * 1000
    report["cage_points"] = len(a)
    mesh["cage_fit"] = report
