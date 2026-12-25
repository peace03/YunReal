"""All-quad mesh from a 2D sewing pattern (GarmentCode pattern specification JSON).

Per panel: boundary vertices at ~h spacing (stitched edge pairs get the SAME segment count), a hex
lattice inside, Delaunay, greedy triangle pairing, then one split of every face into quads (face
centre + edge midpoints). The split keeps seam vertex counts matched and leaves no triangle.
Only numpy and scipy.
"""
from __future__ import annotations

import numpy as np
from scipy.spatial import Delaunay
from scipy.spatial.transform import Rotation


def _rel(start, end, p):
    e = end - start
    return start + p[0] * e + p[1] * np.array([-e[1], e[0]])


def _arc(start, end, radius, large, right, n):
    """SVG arc from start to end (rx = ry = radius, sweep = `right`), as n+1 points."""
    mid, d = (start + end) / 2, end - start
    chord = float(np.linalg.norm(d))
    radius = max(float(radius), chord / 2)
    off = np.sqrt(max(radius * radius - (chord / 2) ** 2, 0.0))
    perp = np.array([-d[1], d[0]]) / chord
    centre = mid + perp * off * (1.0 if bool(large) != bool(right) else -1.0)
    a0 = np.arctan2(*(start - centre)[::-1])
    a1 = np.arctan2(*(end - centre)[::-1])
    delta = (a1 - a0) % (2 * np.pi)
    if not right:
        delta -= 2 * np.pi
    t = a0 + delta * np.linspace(0, 1, n + 1)
    return centre + radius * np.stack([np.cos(t), np.sin(t)], 1)


def edge_polyline(vertices, edge, n=64):
    a = np.asarray(vertices[edge["endpoints"][0]], float)
    b = np.asarray(vertices[edge["endpoints"][1]], float)
    c = edge.get("curvature")
    t = np.linspace(0, 1, n + 1)[:, None]
    if c is None:
        return a + (b - a) * t
    if isinstance(c, list):  # old spec form: one quadratic control point
        c = {"type": "quadratic", "params": [c]}
    if c["type"] == "quadratic":
        p = _rel(a, b, c["params"][0])
        return (1 - t) ** 2 * a + 2 * (1 - t) * t * p + t * t * b
    if c["type"] == "cubic":
        p, q = _rel(a, b, c["params"][0]), _rel(a, b, c["params"][1])
        return (1 - t) ** 3 * a + 3 * (1 - t) ** 2 * t * p + 3 * (1 - t) * t * t * q + t ** 3 * b
    if c["type"] == "circle":
        return _arc(a, b, *c["params"], n)
    raise ValueError(f"unknown curvature {c['type']}")


def resample(poly, n):
    """n+1 points at equal arc length along poly."""
    s = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(poly, axis=0), axis=1))])
    t = np.linspace(0, s[-1], n + 1)
    return np.stack([np.interp(t, s, poly[:, k]) for k in (0, 1)], 1)


def inside(points, loop):
    x, y = points[:, 0], points[:, 1]
    out = np.zeros(len(points), bool)
    for (ax, ay), (bx, by) in zip(loop, np.roll(loop, -1, axis=0)):
        if ay == by:
            continue
        cross = ((ay > y) != (by > y)) & (x < (bx - ax) * (y - ay) / (by - ay) + ax)
        out ^= cross
    return out


def _area(p):
    x, y = p[:, 0], p[:, 1]
    return 0.5 * float(np.dot(x, np.roll(y, -1)) - np.dot(np.roll(x, -1), y))


def triangulate(loop, h):
    """(points, triangles) of the polygon `loop` (its points come first, unchanged), or None when
    a boundary segment is not an edge of the Delaunay triangulation."""
    lo, hi = loop.min(0), loop.max(0)
    rows = []
    for j, y in enumerate(np.arange(lo[1] + h * 0.5, hi[1], h * np.sqrt(3) / 2)):
        xs = np.arange(lo[0] + (h * 0.5 if j % 2 else h), hi[0], h)
        rows.append(np.stack([xs, np.full(len(xs), y)], 1))
    inner = np.concatenate(rows) if rows else np.zeros((0, 2))
    if len(inner):
        inner = inner[inside(inner, loop)]
    a, b = loop, np.roll(loop, -1, axis=0)
    if len(inner):
        d = b - a
        u = np.clip(((inner[:, None] - a[None]) * d).sum(-1) / np.maximum((d * d).sum(-1), 1e-12), 0, 1)
        dist = np.linalg.norm(inner[:, None] - (a + u[..., None] * d), axis=-1).min(1)
        mid, rad = (a + b) / 2, np.linalg.norm(d, axis=1) / 2
        encroach = (np.linalg.norm(inner[:, None] - mid[None], axis=-1) <= rad[None] * 1.05).any(1)
        inner = inner[(dist >= 0.45 * h) & ~encroach]
    pts = np.concatenate([loop, inner])
    tri = Delaunay(pts, qhull_options="Qbb Qc Qz").simplices
    tri = tri[inside(pts[tri].mean(1), loop)]
    p = pts[tri]
    cross = (p[:, 1, 0] - p[:, 0, 0]) * (p[:, 2, 1] - p[:, 0, 1]) - (p[:, 1, 1] - p[:, 0, 1]) * (p[:, 2, 0] - p[:, 0, 0])
    tri, cross = tri[np.abs(cross) > 1e-9], cross[np.abs(cross) > 1e-9]
    tri[cross < 0] = tri[cross < 0][:, ::-1]  # CCW in panel space
    edges = {frozenset((t[i], t[(i + 1) % 3])) for t in tri.tolist() for i in range(3)}
    n = len(loop)
    if any(frozenset((i, (i + 1) % n)) not in edges for i in range(n)):
        return None
    if len(set(tri.ravel().tolist())) != len(pts):
        return None
    return pts, tri.tolist()


def _quad_score(pts, q):
    """Worst corner-angle distance from 90 degrees; None when the quad is not convex."""
    worst = 0.0
    for i in range(4):
        a, b, c = pts[q[i - 1]], pts[q[i]], pts[q[(i + 1) % 4]]
        u, v = a - b, c - b
        if (c - b)[0] * (a - b)[1] - (c - b)[1] * (a - b)[0] <= 1e-9:
            return None
        cos = np.dot(u, v) / (np.linalg.norm(u) * np.linalg.norm(v) + 1e-12)
        worst = max(worst, abs(np.degrees(np.arccos(np.clip(cos, -1, 1))) - 90))
    return worst


def to_quads(pts, tris):
    """Greedy pairing, then split every face into quads. Returns (points, quads, midpoint map)."""
    owner = {}
    for ti, t in enumerate(tris):
        for i in range(3):
            owner[(t[i], t[(i + 1) % 3])] = (ti, t[(i + 2) % 3])
    cands = []
    for (a, b), (ti, c) in owner.items():
        if a < b and (b, a) in owner:
            tj, d = owner[(b, a)]
            q = [a, d, b, c]
            score = _quad_score(pts, q)
            if score is not None and score < 75:
                cands.append((score, ti, tj, q))
    used, faces = set(), []
    for _, ti, tj, q in sorted(cands):
        if ti not in used and tj not in used:
            used |= {ti, tj}
            faces.append(q)
    faces += [t for ti, t in enumerate(tris) if ti not in used]
    out, mids, quads = [p for p in pts], {}, []

    def mid(a, b):
        key = (min(a, b), max(a, b))
        if key not in mids:
            mids[key] = len(out)
            out.append((pts[a] + pts[b]) / 2)
        return mids[key]

    for f in faces:
        centre = len(out)
        out.append(np.mean([pts[i] for i in f], axis=0))
        n = len(f)
        for i in range(n):
            quads.append([f[i], mid(f[i], f[(i + 1) % n]), centre, mid(f[i - 1], f[i])])
    return np.array(out), quads, mids


def mesh_panel(panel, counts, h):
    """counts[i] = boundary segments of edge i. Returns (points2d, quads, edge_vertex_lists)."""
    verts = panel["vertices"]
    loop, starts = [], []
    # Edges form one closed loop but may be listed with either direction.
    prev = None
    flipped = []
    edges = panel["edges"]
    for i, e in enumerate(edges):
        a, b = e["endpoints"]
        if prev is None:
            nxt = edges[(i + 1) % len(edges)]["endpoints"]
            rev = b not in nxt
        else:
            rev = a != prev
        flipped.append(rev)
        prev = a if rev else b
    for e, n, rev in zip(edges, counts, flipped):
        pts = resample(edge_polyline(verts, e), n)
        if rev:
            pts = pts[::-1]
        starts.append(len(loop))
        loop.extend(pts[:-1])
    loop = np.array(loop)
    res = triangulate(loop, h)
    if res is None:
        return None
    pts, tris = res
    ccw = _area(loop) > 0
    out, quads, mids = to_quads(pts, tris)
    nl = len(loop)
    edge_verts = []
    for start, n, rev in zip(starts, counts, flipped):
        walk = [(start + k) % nl for k in range(n + 1)]
        chain = [walk[0]]
        for a, b in zip(walk[:-1], walk[1:]):
            chain += [mids[(min(a, b), max(a, b))], b]
        edge_verts.append(chain[::-1] if rev else chain)  # in endpoints[0] -> endpoints[1] order
    del ccw
    return out, quads, edge_verts


def place(panel, pts2d):
    """Panel 2D (cm) -> body space (m)."""
    r = Rotation.from_euler("XYZ", panel["rotation"], degrees=True)
    p3 = r.apply(np.column_stack([pts2d, np.zeros(len(pts2d))])) + np.asarray(panel["translation"], float)
    return p3 / 100.0


def mesh_pattern(spec, h_cm=2.5):
    """spec = {"panels": {...}, "stitches": [...]} -> mesh dict (metres)."""
    panels, stitches = spec["panels"], spec.get("stitches", [])
    names = sorted(panels)
    length = {(n, i): float(np.linalg.norm(np.diff(edge_polyline(panels[n]["vertices"], e), axis=0), axis=1).sum())
              for n in names for i, e in enumerate(panels[n]["edges"])}
    # Boundary segments are counted before the split doubles them, hence 2h.
    counts = {k: max(1, int(round(v / (2 * h_cm)))) for k, v in length.items()}
    pairs = [((s[0]["panel"], s[0]["edge"]), (s[1]["panel"], s[1]["edge"])) for s in stitches]
    for _ in range(4):  # an edge can take part in more than one stitch: propagate
        for a, b in pairs:
            counts[a] = counts[b] = max(counts[a], counts[b])
    for scale in (1.0, 0.75, 0.55, 0.4):
        meshes = {}
        for n in names:
            res = None
            for inner in (scale, scale * 0.8, scale * 0.6, scale * 0.45):
                res = mesh_panel(panels[n], [counts[(n, i)] for i in range(len(panels[n]["edges"]))],
                                 2 * h_cm * inner)
                if res:
                    break
            if not res:
                break
            meshes[n] = res
        if len(meshes) == len(names):
            break
        counts = {k: max(1, int(np.ceil(v / (2 * h_cm * scale * 0.75)))) for k, v in length.items()}
        for _ in range(4):
            for a, b in pairs:
                counts[a] = counts[b] = max(counts[a], counts[b])
    else:
        raise ValueError(f"panel '{n}' could not be triangulated")

    positions, flat, quads, ranges, base = [], [], [], [], {}
    for n in names:
        pts, q, _ = meshes[n]
        base[n] = len(flat)
        ranges.append({"name": n, "first_vertex": len(flat), "vertex_count": len(pts),
                       "first_quad": len(quads), "quad_count": len(q)})
        p3 = place(panels[n], pts)
        normal = Rotation.from_euler("XYZ", panels[n]["rotation"], degrees=True).apply([0, 0, 1])
        outward = np.array([p3[:, 0].mean(), 0.0, p3[:, 2].mean()])
        flip = float(np.dot(normal, outward)) < 0  # back panels face +Z in panel space
        quads += [[base[n] + i for i in (f[::-1] if flip else f)] for f in q]
        positions.extend(p3.tolist())
        flat.extend((pts / 100.0).tolist())
    seams = []
    for (na, ia), (nb, ib) in pairs:
        a = [base[na] + i for i in meshes[na][2][ia]]
        b = [base[nb] + i for i in meshes[nb][2][ib]]
        if len(a) != len(b):
            raise ValueError(f"seam vertex counts differ: {na}[{ia}]={len(a)} {nb}[{ib}]={len(b)}")
        fwd = sum(np.linalg.norm(np.subtract(positions[i], positions[j])) for i, j in zip(a, b))
        rev = sum(np.linalg.norm(np.subtract(positions[i], positions[j])) for i, j in zip(a, b[::-1]))
        if rev < fwd:
            b = b[::-1]
        seams.extend([i, j] for i, j in zip(a, b) if i != j)
    return {"units": "m", "positions": positions, "pattern_uv": flat, "quads": quads,
            "seams": seams, "panels": ranges, "uvs": pack_uvs(flat, ranges)}


def pack_uvs(flat, ranges, margin=0.01):
    """Shelf-pack the panels' flat shapes (true relative scale) into the unit square."""
    boxes = []
    for r in ranges:
        p = np.array(flat[r["first_vertex"]: r["first_vertex"] + r["vertex_count"]])
        boxes.append((p, p.min(0), p.max(0) - p.min(0)))
    width = max(np.sqrt(sum((s + margin).prod() for _, _, s in boxes)) * 1.15, max(s[0] for _, _, s in boxes) + margin)
    x = y = shelf = 0.0
    offs = [None] * len(boxes)
    for i in sorted(range(len(boxes)), key=lambda i: -boxes[i][2][1]):
        w, hgt = boxes[i][2] + margin
        if x + w > width and x > 0:
            x, y, shelf = 0.0, y + shelf, 0.0
        offs[i] = np.array([x, y])
        x, shelf = x + w, max(shelf, hgt)
    scale = 1.0 / max(width, y + shelf)
    uvs = []
    for (p, lo, _), off in zip(boxes, offs):
        uvs.extend(((p - lo + off + margin / 2) * scale).tolist())
    return uvs


def write_obj(path, mesh, name):
    with open(path, "w", encoding="utf-8") as f:
        f.write(f"# YunReal pack:garment (quads, UVs; metres, Y up)\no {name}\n")
        for p in mesh["positions"]:
            f.write("v %.6f %.6f %.6f\n" % tuple(p))
        for t in mesh["uvs"]:
            f.write("vt %.6f %.6f\n" % tuple(t))
        for r in mesh["panels"]:
            f.write(f"g {r['name']}\n")
            for q in mesh["quads"][r["first_quad"]: r["first_quad"] + r["quad_count"]]:
                f.write("f " + " ".join(f"{i + 1}/{i + 1}" for i in q) + "\n")
