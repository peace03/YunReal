"""One UV layout for every MHR body and LOD (Phase J-2b, pack:body). NumPy only at run time.

  python -P packs/body/tools/mhr_uv.py check                 overlap, distortion and LOD inheritance of the shipped layout
  python -P packs/body/tools/mhr_uv.py unwrap [--blender X]  rebuild packs/body/data/mhr_lod1_uv.txt (needs Blender)

The neutral LOD 1 mesh is unwrapped once. Seams follow MHR's own edge loops: armpits, inner arms, wrists, crotch,
inner legs, ankles, soles and the midline from the crown down the back of the neck; the face and throat have none.
Body shapes share the topology, so they share the layout. Other LODs read it by barycentric coordinates.
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import subprocess
import sys
import tempfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mhr_correctives import closest_points  # noqa: E402
from mhr_rig import LODS, _load_npz, default_model_dir  # noqa: E402

DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data", "mhr_lod1_uv.txt")


def native(folder: str, lod: int) -> dict:
    """MHR's own atlas: only its seams and its LOD correspondence are used, not the coordinates."""
    names = {"schema_version", "base_shape", "shape_vectors", "faces", "skin_indices", "skin_weights", "texcoords", "texcoord_faces"}
    d = _load_npz(folder, f"mhr-assets-v1-lod{lod}.zip", f"lod{lod}.npz", names)
    return {"positions": d["base_shape"].astype(float), "faces": d["faces"].astype(int), "uv": d["texcoords"].astype(float),
            "uv_faces": d["texcoord_faces"].astype(int)}


def islands(uv_faces, count: int):
    """Chart number of every triangle."""
    parent = np.arange(count)

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    for t in uv_faces:
        for k in (1, 2):
            parent[find(t[k])] = find(t[0])
    return np.unique([find(t[0]) for t in uv_faces], return_inverse=True)[1].ravel()


def seam_edges(faces, uv_faces):
    edges: dict = {}
    for t, u in zip(faces.tolist(), uv_faces.tolist()):
        for k in range(3):
            a, b, x, y = t[k], t[(k + 1) % 3], u[k], u[(k + 1) % 3]
            edges.setdefault((min(a, b), max(a, b)), []).append((x, y) if a < b else (y, x))
    return [e for e, sides in edges.items() if len(sides) != 2 or sides[0] != sides[1]]


def write_layout(path: str, uv) -> None:
    """One "u v" line per UV vertex of MHR LOD 1, in 1/65535; the triangles are the model's own."""
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("# YunReal UV layout for MHR v1.2.2 LOD 1: u v per UV vertex, in 1/65535, v up\n")
        f.writelines(f"{u} {v}\n" for u, v in uv)


def layout(folder: str, lod: int):
    """(uvs, uv triangles) of an LOD, v up. LOD 1 is the shipped layout, the others look themselves up in it."""
    ref = native(folder, 1)
    uv, uv_faces = np.loadtxt(DATA, dtype=int) / 65535.0, ref["uv_faces"]
    if uv.shape != ref["uv"].shape:
        raise SystemExit(f"{DATA} does not match the model's UV vertices")
    if lod == 1:
        return uv, uv_faces, None
    own = native(folder, lod)
    chart, own_chart = islands(ref["uv_faces"], len(ref["uv"])), islands(own["uv_faces"], len(own["uv"]))
    # The two atlases have the same charts; pair them by their centres in the atlas.
    centre = np.stack([ref["uv"][ref["uv_faces"][chart == c]].reshape(-1, 2).mean(0) for c in range(chart.max() + 1)])
    size = np.bincount(own_chart)
    pair = [int(((centre - own["uv"][own["uv_faces"][own_chart == c]].reshape(-1, 2).mean(0)) ** 2).sum(1).argmin()) for c in range(len(size))]
    if sorted(pair) != list(range(len(centre))):
        raise ValueError(f"LOD {lod} and LOD 1 atlases have different charts")
    label = np.zeros(len(own["uv"]), int)
    label[own["uv_faces"]] = np.array(pair)[own_chart][:, None]
    flat = lambda x: np.pad(x, ((0, 0), (0, 1)))  # noqa: E731
    face, bary, distance = closest_points(flat(own["uv"]), flat(ref["uv"]), ref["uv_faces"], (label, chart))
    out = np.einsum("nk,nkj->nj", bary, uv[uv_faces[face]])
    out, moved = _unfold(out, own["uv_faces"])
    # The same lookup on the surface: how far the matched points are apart.
    on_ref = np.einsum("nk,nkj->nj", bary, ref["positions"][ref["faces"][face]])
    at = np.zeros((len(own["uv"]), 3))
    at[own["uv_faces"]] = own["positions"][own["faces"]]
    return out, own["uv_faces"], {"atlas_distance_max": float(distance.max()), "surface_distance_cm": np.linalg.norm(on_ref - at, axis=1), "unfolded_uvs": moved}


def _unfold(uv, uv_faces, rounds: int = 60):
    """A coarser triangle can fold where the fine layout curves: its free corners move to the mean of their neighbours."""
    edges = np.sort(uv_faces[:, [0, 1, 1, 2, 2, 0]].reshape(-1, 2), 1)
    pairs, used = np.unique(edges, axis=0, return_counts=True)
    border = np.zeros(len(uv), bool)
    border[pairs[used == 1]] = True
    both = np.concatenate([pairs, pairs[:, ::-1]])
    out, moved = uv.copy(), set()
    for _ in range(rounds):
        folded = _signed_area(out, uv_faces) <= 0
        if not folded.any():
            break
        for v in np.unique(uv_faces[folded]):
            if not border[v]:
                out[v] = out[both[both[:, 0] == v, 1]].mean(0)
                moved.add(int(v))
    return out, len(moved)


def coverage(uv, uv_faces, res: int = 4096):
    """How many triangles cover each texel centre."""
    count = np.zeros(res * res, np.uint16)
    t = uv[uv_faces] * res
    turned = _signed_area(uv, uv_faces) < 0
    t[turned] = t[turned][:, [0, 2, 1]]
    x0 = np.maximum(np.floor(t.min(1) - 0.5).astype(int), 0)
    x1 = np.minimum(np.ceil(t.max(1) - 0.5).astype(int), res - 1)
    span = (x1 - x0).max(1) + 1
    size = 2 ** np.ceil(np.log2(np.maximum(span, 1))).astype(int)
    for k in np.unique(size):  # triangles of similar size share one sample grid
        rows = np.nonzero(size == k)[0]
        ys, xs = np.mgrid[0:k, 0:k].reshape(2, -1)
        step = max(1, 4_000_000 // (k * k))
        for s in range(0, len(rows), step):
            r = rows[s:s + step]
            px, py = x0[r, 0, None] + xs, x0[r, 1, None] + ys
            inside = (px < res) & (py < res)
            for i in range(3):  # strictly inside: shared edges do not count twice
                p, q = t[r, i], t[r, (i + 1) % 3]
                inside &= (q - p)[:, 0, None] * (py + 0.5 - p[:, 1, None]) - (q - p)[:, 1, None] * (px + 0.5 - p[:, 0, None]) > 1e-6
            count += np.bincount((py * res + px)[inside], minlength=res * res).astype(np.uint16)
    return count.reshape(res, res)


def distortion(positions, faces, uv, uv_faces) -> dict:
    """Area-weighted stretch of the surface -> UV map: anisotropy (1 = shape kept) and texel scale / mean."""
    a, b, c = (positions[faces[:, k]] for k in range(3))
    e1, e2 = b - a, c - a
    n = np.cross(e1, e2)
    area = np.linalg.norm(n, axis=1) / 2
    ok = area > 1e-9
    length = np.linalg.norm(e1, axis=1)
    x = e1 / np.maximum(length, 1e-12)[:, None]
    y = np.cross(n / np.maximum(2 * area, 1e-12)[:, None], x)
    local = np.stack([np.stack([length, (e2 * x).sum(1)], 1), np.stack([0 * length, (e2 * y).sum(1)], 1)], 1)
    t = uv[uv_faces]
    j = np.stack([t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]], 2)[ok] @ np.linalg.inv(local[ok])
    s = np.linalg.svd(j, compute_uv=False)
    w = area[ok] / area[ok].sum()
    scale = np.sqrt(s[:, 0] * s[:, 1])
    scale = scale / np.sqrt((scale ** 2 * w).sum())
    ratio = s[:, 0] / np.maximum(s[:, 1], 1e-12)

    def at(v, share):
        order = np.argsort(v)
        return round(float(v[order][np.searchsorted(np.cumsum(w[order]), share)]), 3)
    return {"anisotropy_p50": at(ratio, 0.5), "anisotropy_p95": at(ratio, 0.95), "scale_p5": at(scale, 0.05), "scale_p95": at(scale, 0.95),
            "flipped_triangles": int(min((np.linalg.det(j) <= 0).sum(), (np.linalg.det(j) >= 0).sum()))}


def quality(positions, faces, uv, uv_faces, res: int = 4096) -> dict:
    count = coverage(uv, uv_faces, res)
    return {"coverage": round(float((count > 0).mean()), 4), "overlap_texels": int((count > 1).sum()),
            **distortion(positions, faces, uv, uv_faces), "in_unit_square": bool(uv.min() >= 0 and uv.max() <= 1)}


def pack(uv, uv_faces, res: int = 1024, margin: int = 4):
    """Bottom-left raster packing of the charts at one common scale, in quarter turns."""
    chart = islands(uv_faces, len(uv))
    order = np.argsort(-np.bincount(chart, _signed_area(uv, uv_faces)))
    unit = 1.0 / np.sqrt(_signed_area(uv, uv_faces).sum())  # scale at which the charts would fill the square
    shapes = []
    for c in order:
        pts = np.unique(uv_faces[chart == c])
        p = uv[pts] * unit
        best = min(np.linspace(0, np.pi / 2, 45, endpoint=False), key=lambda t: np.prod(np.ptp(p @ _rot(t), axis=0)))
        p = p @ _rot(best)
        p -= p.min(0)
        size = p.max()
        filled = np.argwhere(coverage(p / size, np.searchsorted(pts, uv_faces[chart == c]), 1024) > 0)[:, ::-1]
        shapes.append((pts, p, (filled + 0.5) / 1024 * size))

    def attempt(scale):
        used = np.zeros((res, res), bool)
        placed = []
        for pts, p, filled in shapes:
            spot = None
            for quarter in range(4):
                turn = np.round(_rot(quarter * np.pi / 2))
                q = p @ turn * scale
                low = q.min(0)
                w, h = np.ceil((q.max(0) - low) * res).astype(int) + 2 * margin + 1
                if max(w, h) > res:
                    continue
                cell = ((filled @ turn * scale - low) * res).astype(int) + margin
                mask = np.zeros((h, w), bool)
                mask[cell[:, 1], cell[:, 0]] = True
                for _ in range(margin // 2 + 1):  # half the margin on each side, plus the texel the samples may miss
                    grown = mask.copy()
                    grown[1:] |= mask[:-1]
                    grown[:-1] |= mask[1:]
                    grown[:, 1:] |= mask[:, :-1]
                    grown[:, :-1] |= mask[:, 1:]
                    mask = grown
                hit = np.fft.irfft2(np.fft.rfft2(used) * np.conj(np.fft.rfft2(mask, (res, res))), (res, res))
                free = np.argwhere(hit[:res - h + 1, :res - w + 1] < 0.5)
                if len(free) and (spot is None or free[0][0] + h < spot[0]):
                    y, x = free[0]
                    spot = (y + h, x, y, q - low, mask)
            if spot is None:
                return None
            _, x, y, q, mask = spot
            used[y:y + mask.shape[0], x:x + mask.shape[1]] |= mask
            placed.append((pts, q + (np.array([x, y]) + margin) / res))
        return placed
    lo, hi, result = 0.3, 1.0, None
    for _ in range(7):
        mid = (lo + hi) / 2
        got = attempt(mid)
        lo, hi, result = (mid, hi, got) if got else (lo, mid, result)
    if result is None:
        raise ValueError("the charts do not fit")
    out = np.zeros_like(uv)
    for pts, q in result:
        out[pts] = q
    return out


def _rot(t):
    return np.array([[np.cos(t), np.sin(t)], [-np.sin(t), np.cos(t)]])


def _signed_area(uv, uv_faces):
    a, b, c = (uv[uv_faces[:, k]] for k in range(3))
    return ((b - a)[:, 0] * (c - a)[:, 1] - (b - a)[:, 1] * (c - a)[:, 0]) / 2


def unwrap(args) -> int:
    folder = args.models or default_model_dir()
    exe = args.blender or next(iter(sorted(glob.glob("C:/Program Files/Blender Foundation/*/blender.exe"), reverse=True)), "blender")
    m = native(folder, 1)
    with tempfile.TemporaryDirectory(prefix="yr_uv_") as tmp:
        source, target = os.path.join(tmp, "mesh.json"), os.path.join(tmp, "uv.json")
        with open(source, "w", encoding="utf-8") as f:
            json.dump({"positions": m["positions"].tolist(), "triangles": m["faces"].tolist(), "seams": seam_edges(m["faces"], m["uv_faces"])}, f)
        script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "mhr_unwrap_blender.py")
        run = subprocess.run([exe, "--background", "--factory-startup", "--python-exit-code", "1", "--python", script, "--", source, target],
                             capture_output=True, text=True, errors="replace", creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        if run.returncode:
            raise SystemExit("Blender failed:\n" + (run.stdout + run.stderr)[-3000:])
        with open(target, encoding="utf-8") as f:
            corners = np.array(json.load(f))
    # Corners back to shared UVs: the seams are the same, so the native corner numbering fits.
    uv = np.zeros((len(m["uv"]), 2))
    uv[m["uv_faces"]] = corners
    if np.abs(uv[m["uv_faces"]] - corners).max() > 1e-5:
        raise SystemExit("the unwrap split an edge that is not a seam")
    uv = pack(uv, m["uv_faces"])
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    write_layout(args.out, np.rint(uv * 65535).astype(int))
    return 0


def check(args) -> int:
    folder = args.models or default_model_dir()
    failed = False
    for lod in [args.lod] if args.lod else LODS:
        m = native(folder, lod)
        uv, uv_faces, match = layout(folder, lod)
        q = quality(m["positions"], m["faces"], uv, uv_faces, args.res)
        seams = seam_edges(m["faces"], uv_faces)
        d = m["positions"][np.array(seams)]
        q["seam_length_cm"] = round(float(np.linalg.norm(d[:, 0] - d[:, 1], axis=1).sum()), 1)
        q["uv_vertices"] = len(uv)
        if match:
            q["surface_match_cm"] = {"mean": round(float(match["surface_distance_cm"].mean()), 3), "max": round(float(match["surface_distance_cm"].max()), 3)}
            q["unfolded_uvs"] = match["unfolded_uvs"]
        print(json.dumps({"lod": lod, "layout": "yunreal", **q}))
        print(json.dumps({"lod": lod, "layout": "MHR native", **quality(m["positions"], m["faces"], m["uv"], m["uv_faces"], args.res)}))
        failed |= q["overlap_texels"] > 0 or q["flipped_triangles"] > 0 or not q["in_unit_square"]
    return int(failed)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["check", "unwrap"])
    ap.add_argument("--models", default="")
    ap.add_argument("--blender", default="")
    ap.add_argument("--out", default=DATA)
    ap.add_argument("--lod", type=int, choices=LODS, default=0, help="check this LOD only")
    ap.add_argument("--res", type=int, default=4096)
    args = ap.parse_args()
    return {"check": check, "unwrap": unwrap}[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
