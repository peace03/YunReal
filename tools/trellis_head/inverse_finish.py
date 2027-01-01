"""Apply a local inverse fit and groom edits to the packaged Option 1 person.

usage: python -I inverse_finish.py <opt1 keep folder> <local fit.npz> <local output.yhuman>
The shared pool, GNM cage, displacement and eye geometry are reused byte for byte.
"""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np
from scipy import ndimage
from scipy.spatial import cKDTree

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / "mv_recon"), str(HERE.parent / "nobody_port")]

import yhuman
from eye_parts import surface
from hair_volume import flat, octahedral, unit, words16
from pack_gnm import Chart
from strand_roots import Roots, cross_normals, halves, moved, to_halves


def roots_of(person, xyz, tris):
    bary = person["strand_barycentric"].astype(float) / 65535
    triangle = person["strand_triangle"][:, 0]
    where = (xyz[tris[triangle]] * np.c_[1 - bary.sum(1), bary][..., None]).sum(1)
    return where, triangle, bary


def face_regions(place, eyes, on):
    """Soft head-space masks in mm, using the upper lash roots as eye anchors."""
    def region(offset, extent):
        points = eyes + np.array([[-offset[0], *offset[1:]], offset])
        d2 = (((place[..., None, :] - points) / extent) ** 2).sum(-1).min(-1)
        t = np.clip((1 - d2) / 0.75, 0, 1)
        return t * t * (3 - 2 * t) * on

    cheek = region((3, -17, -4), (18, 18, 18))
    temple = region((28, -10, -23), (18, 25, 19))
    lateral_cheek = region((25, -50, -17), (21, 41, 20))
    return cheek, temple, lateral_cheek


def skin_tables(person, fit, eyes):
    grids = person["learned_grids"].view(np.float16).astype(np.float32)
    fields = person["skin_colour_fields"].view(np.float16).astype(np.float32)
    skin = person["skin_fields"].view(np.float16).astype(np.float32)
    params = person["param_layers"].copy()
    cheek, temple, lateral_cheek = face_regions(fit["place_mm"], eyes, fit["on"])
    mask = np.maximum(cheek, temple)

    old_mean = np.median(grids[0, ..., :2].reshape(-1, 2), axis=0)
    new_mean = fit["log_pigment"]
    high_blood = np.clip((fields[1, ..., 1] - 0.045) / 0.035, 0, 1)
    lining = ndimage.gaussian_filter(high_blood, 2.5)
    # The low-frequency pigment depression can be a baked-in shadow. Keep the fine residual (including moles).
    pigment = fields[4, ..., :2]
    local = ndimage.gaussian_filter(pigment, sigma=(2.3, 2.3, 0))
    # Increased melanin darkens the skin. Remove local upward pigment excursions, not depressions in pigment.
    ceiling = ndimage.grey_opening(local, size=(23, 23, 1))
    repaired = pigment - mask[..., None] * 0.75 * (local - ceiling) * np.array([1.0, 0.55])
    grids[0, ..., :2] = new_mean
    preserve = lining[..., None]
    fields[4, ..., :2] = repaired * (1 - preserve) + (pigment + old_mean - new_mean) * preserve
    absolute = np.exp(np.clip(new_mean + repaired, np.log(0.001), np.log(0.15)))
    fields[1, ..., :2] = fields[1, ..., :2] * preserve + absolute * (1 - preserve)

    # P5.y scales the normal slopes; P6/P7.x scale the dry/wet lobe amplitude.
    # Map the fit to the procedural shader with the old effective roughness as the reference.
    rough_scale = np.clip((float(fit["roughness"]) / 0.45) ** 2, 0.45, 2.4)
    spec_scale = np.clip(float(fit["specular"]) / 0.028, 0.10, 2.0)
    material = 1 + (rough_scale - 1) * (1 - lining)
    gloss = 1 + (spec_scale - 1) * (1 - lining)
    n = skin.shape[1]
    for tile, channel, limit, mul in ((5, 1, 2, material), (6, 0, 4, gloss), (7, 0, 8, gloss)):
        skin[tile, ..., channel] = np.clip(skin[tile, ..., channel] * mul, 0, limit)
        y, x = (tile // 4) * n, (tile % 4) * n
        params[0, y:y+n, x:x+n, channel] = np.round(255 * skin[tile, ..., channel] / limit)

    # The veil-off render isolates a stripe extending from the temple across the outer cheek.
    # Soften its baked attenuation on the exposed cheek and fade before reaching the hairline.
    veil = person["hair_veil"].copy()
    exposed = np.maximum(temple, lateral_cheek)[..., None]
    for layer, channels in ((0, 4), (1, 3)):
        current = veil[layer, ..., :channels].astype(float)
        neighbours = ndimage.gaussian_filter(current, sigma=(4.5, 4.5, 0))
        lift = 0.72 * (255 - current) + 0.28 * np.maximum(neighbours - current - 5, 0)
        veil[layer, ..., :channels] = np.round(current + exposed * lift).astype(np.uint8)
    return {
        "learned_grids": grids.astype(np.float16).view(np.uint16),
        "skin_colour_fields": fields.astype(np.float16).view(np.uint16),
        "skin_fields": skin.astype(np.float16).view(np.uint16),
        "param_layers": params, "hair_veil": veil,
    }


def lash_rows(person, xyz, uv, tris, weld, places, tri, bary):
    kind = person["strand_kind"][:, 0] & 255
    lashes = np.flatnonzero(np.isin(kind, (3, 4)))
    if len(lashes) < 2 or np.any(np.diff(lashes) != 1):
        raise ValueError("expected one contiguous run of eyelashes")
    edited = {key: value.copy() for key, value in person.items() if key.startswith("strand_")}
    upper = lashes[kind[lashes] == 3]
    curve = halves(edited["strand_curve"][upper])
    neighbors = cKDTree(places[upper]).query(places[upper], k=min(5, len(upper)))[1]
    centre = np.median(curve[neighbors], axis=1)
    curve[:, 0] = np.clip(1.18 * (0.8 * curve[:, 0] + 0.2 * centre[:, 0]), -600, 700)
    curve[:, 1] *= 0.78
    edited["strand_curve"][upper] = to_halves(curve)
    proposals = {}
    for category in (3, 4):
        selected = lashes[kind[lashes] == category]
        if len(selected) < 2:
            continue
        _, peer = cKDTree(places[selected]).query(places[selected], k=2)
        pairs = np.unique(np.sort(np.c_[selected, selected[peer[:, 1]]], axis=1), axis=0)
        aa, bb = pairs.T
        uv_root = (uv[tris[tri]] * np.c_[1 - bary.sum(1), bary][..., None]).sum(1)
        midpoint = (places[aa] + places[bb]) * 0.5
        gap = cKDTree(places[selected]).query(midpoint)[0]
        good = (gap > 0.20) & (gap < 0.90) & (np.linalg.norm(uv_root[aa] - uv_root[bb], axis=1) < 0.014)
        for parent, other, point, spacing in zip(aa[good], bb[good], midpoint[good], gap[good]):
            proposals[(int(parent), int(other))] = (float(spacing), point, (uv_root[parent] + uv_root[other]) * 0.5)
    if not proposals:
        return edited, 0
    pairs = sorted(proposals, key=lambda pair: proposals[pair][0], reverse=True)[:len(upper) // 2]
    parent = np.array(pairs)[:, 0]
    goal = np.array([proposals[pair][1] for pair in pairs])
    query = np.array([proposals[pair][2] for pair in pairs])
    target, weights, miss = Chart(uv, tris)(query)
    new_place = (xyz[tris[target]] * np.c_[1 - weights.sum(1), weights][..., None]).sum(1)
    keep = (miss < 1e-4) & (np.linalg.norm(new_place - goal, axis=1) < 0.45)
    parent, target, weights = parent[keep], target[keep], weights[keep]
    if not len(parent):
        return edited, 0
    normal = cross_normals(xyz, tris, weld)
    extra = {key: value[parent].copy() for key, value in edited.items()}
    extra.update(moved(extra, Roots(xyz, normal, tris, tri[parent], bary[parent]),
                       Roots(xyz, normal, tris, target, weights)))
    extra["strand_triangle"][:, 0] = target
    packed_weights = np.floor(65535 * weights).astype(np.uint16)
    extra["strand_barycentric"][:] = packed_weights
    extent = halves(extra["strand_extent"])
    extent *= [0.84, 0.82]
    extra["strand_extent"][:] = to_halves(extent)
    # Renderer requires upper and lower lashes to form a single run.
    at = lashes[-1] + 1
    return {key: np.concatenate([value[:at], extra[key], value[at:]]) for key, value in edited.items()}, len(parent)


def parting(groom, xyz, tris, weld, rows, info, packed_guides):
    points = groom["guides"]
    start, end = groom["part"]
    tangent = unit(end - start)
    left = unit(np.cross([0, 1, 0], tangent))
    if np.linalg.norm(left) < 0.5:
        raise ValueError("the parting must run along the crown")
    n = cross_normals(xyz, tris, weld)
    top = np.flatnonzero(n[:, 1] > 0.35)
    if not len(top):
        raise ValueError("could not find upward-facing scalp")
    targets = start + np.linspace(0.12, 0.85, 22)[:, None] * (end - start)
    targets = (targets[:, None] + np.array([-1.7, 1.7])[None, :, None] * left).reshape(-1, 3)
    _, near = cKDTree(xyz[top]).query(targets)
    idx = top[near]
    scalp = xyz[idx] + 0.45 * n[idx]
    rooted = points[:, 0]
    guide_tree = cKDTree(rooted)
    # A scalp can have dense roots and still show through because the guides leave the parting at once.
    # Sample the visible canopy above both banks separately from the roots.
    segment = np.diff(points, axis=1)
    fraction = np.linspace(0, 1, 7)[None, None, :, None]
    samples = (points[:, :-1, None] + segment[:, :, None] * fraction).reshape(-1, 3)
    crown = samples[samples[:, 1] >= scalp[:, 1].min() - 3]
    if not len(crown):
        return rows, info, packed_guides, 0
    probe = scalp[:, None] + n[idx, None] * np.array([4.0, 6.5])[None, :, None]
    above_gap = cKDTree(crown).query(probe)[0].max(axis=1)
    used = set()
    parents, new_guides, new_normals = [], [], []
    for root, normal, target, canopy_gap in zip(scalp, n[idx], targets, above_gap):
        if np.linalg.norm(root - target) > 22 or (guide_tree.query(root)[0] < 2.5 and canopy_gap < 1.6):
            continue
        distance, near = guide_tree.query(root, k=min(32, len(rooted)))
        sign = np.sign((target - start) @ left)
        # Reuse the flow on the same side of the parting, so the new roots leave a fine seam.
        same = (sign * ((rooted[near] - start) @ left) > 0) & (distance < 16)
        eligible = near[same]
        if not len(eligible) or any(np.linalg.norm(root - old[0]) < 2.0 for old in new_guides):
            continue
        donor = next((int(i) for i in eligible if int(i) not in used), None)
        if donor is None:
            continue
        path = points[donor]
        s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(path, axis=0), axis=1))]
        f = np.clip(1 - s / 36, 0, 1)
        f = f * f * (3 - 2 * f)
        path = path + f[:, None] * (root - path[0])
        lift = min(canopy_gap, 2.8) * np.sin(np.pi * np.clip(s / 22, 0, 1)) ** 2
        path = path + lift[:, None] * normal
        bend = unit(np.gradient(path, axis=0))
        frames = flat(unit(groom["normals"][donor] * (1 - f[:, None]) + normal * f[:, None]), bend)
        if np.any(np.linalg.norm(frames, axis=1) < 0.5):
            continue
        used.add(donor)
        parents.append(donor)
        new_guides.append(path)
        new_normals.append(frames)
    if not parents:
        return rows, info, packed_guides, 0

    first, count, size, _ = map(int, info)
    indices = rows["strand_direction"].view(np.uint32).reshape(-1)
    children, guide_ids, packed = [], [], []
    guide_array = packed_guides.reshape(len(rooted), size, 6)
    for parent, path, frames in zip(parents, new_guides, new_normals):
        strands = np.flatnonzero(indices[first:first + count] == parent)[:6] + first
        if not len(strands):
            continue
        guide_ids.extend([len(rooted) + len(packed)] * len(strands))
        children.extend(strands)
        table = guide_array[parent].copy()
        p = path / 1000
        table[:, 0] = words16(p[:, :2].astype(np.float16))
        table[:, 1] = words16(np.c_[p[:, 2], np.zeros(size)].astype(np.float16))
        table[:, 2] = octahedral(frames)
        packed.append(table)
    if not children:
        return rows, info, packed_guides, 0
    children = np.array(children)
    extra = {k: value[children].copy() for k, value in rows.items()}
    extra["strand_direction"][:] = np.asarray(guide_ids, np.uint32).view(extra["strand_direction"].dtype).reshape(extra["strand_direction"].shape)
    # Keep the child offsets small so a strand on one bank does not start in the seam.
    offsets = np.round(extra["strand_barycentric"].view(np.int16) * 0.35).astype(np.int16)
    extra["strand_barycentric"][:] = offsets.view(extra["strand_barycentric"].dtype)
    result = {k: np.concatenate([value, extra[k]]) for k, value in rows.items()}
    info = info.copy()
    info[1] += len(children)
    return result, info, np.concatenate([packed_guides, np.concatenate(packed)]), len(packed)


def main(keep, fit_path, out_path):
    keep = Path(keep)
    source = keep / "h2.yhuman"
    original = yhuman.Container(source)
    person = yhuman.yrnb.read(source)
    pool = yhuman.yrnb.read(keep / "pool.yhpool")
    xyz, uv, tris, weld = surface(pool, person, welded=True)
    place, tri, bary = roots_of(person, xyz, tris)
    upper = place[(person["strand_kind"][:, 0] & 255) == 3]
    if len(upper) < 4:
        raise ValueError("upper lash roots are needed to place the face masks")
    middle = np.median(upper[:, 0])
    eyes = np.array([np.median(upper[upper[:, 0] <= middle], axis=0), np.median(upper[upper[:, 0] > middle], axis=0)])
    with np.load(fit_path) as fit:
        updated = skin_tables(person, fit, eyes)
    rows, added = lash_rows(person, xyz, uv, tris, weld, place, tri, bary)
    info = person["long_hair"].copy()
    info[0] += added
    with np.load(keep / "h1_guides.npz") as groom:
        rows, info, guides, filled = parting(groom, xyz, tris, weld, rows, info, person["hair_guides"])
    points = (rows["strand_kind"][:, 0] >> 8) & 255
    if np.any((points < 2) | (points > 63)):
        raise ValueError("groom contains a strand with an invalid point count")
    if np.sum(points - 1, dtype=np.int64) >= (1 << 20) - 48000 or np.sum(points, dtype=np.int64) >= 1 << 21:
        raise ValueError("groom exceeds the renderer segment or point limit")
    print(f"{added} lashes planted; {filled} guide curves added along the parting")
    updated.update(rows, long_hair=info, hair_guides=guides)
    writer = yhuman.Writer()
    for name, entry in original.entries.items():
        if name in updated:
            writer.put(name, updated[name], entry["section"], entry["filter"])
        else:
            writer.copy(original, name, entry["section"])
    writer.write(Path(out_path), yhuman.HUMAN_MAGIC, original.head)


if __name__ == "__main__":
    main(*sys.argv[1:])
