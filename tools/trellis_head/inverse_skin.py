"""Fit one skin material and a light per view on a fixed GNM head.

usage: python -I inverse_skin.py <opt1 keep folder> <views.json> <view masks folder>
                                <Nobody checkout> <local fit.npz> <local report.json>
The shirt reflectance and fixed oxygenation are calibration assumptions.
All output depends on the local portraits and belongs outside Git.
"""
from __future__ import annotations

import json
import sys
import time
from pathlib import Path
from types import SimpleNamespace

import numpy as np
import torch
from scipy import ndimage
from torch.nn import functional as F

sys.path.insert(0, str(Path(__file__).resolve().parent))
import person_colour as colour
from eye_parts import surface
from skin_model import Skin, lab

SHIRT = 0.80
BOUND_LOW = (0.15, 0.002)
BOUND_HIGH = (0.80, 0.12)


def atlas(pool, person, refined):
    xyz, uv, tris, weld = surface(pool, person, welded=True)
    layout = SimpleNamespace(uv=uv, weld=weld)
    data = colour.square(layout, refined["x"], tris)
    uv_xy = torch.tensor(uv * colour.N, dtype=data[3].dtype, device=data[3].device)
    tri = torch.tensor(tris, device=uv_xy.device)
    z = torch.ones(len(uv), device=uv_xy.device)
    hit = colour.raster.rasterize(uv_xy, z, tri, colour.N, colour.N)
    cells, corners, weights = colour.raster.pixels(hit, uv_xy, z, tri)
    world = torch.zeros_like(torch.from_numpy(data[0]), device=uv_xy.device)
    world[cells[:, 0], cells[:, 1]] = colour.raster.interpolate(
        torch.tensor(xyz, dtype=weights.dtype, device=weights.device), corners, weights
    ).to(world.dtype)
    return data, world.cpu().numpy()


def observations(refined, config, masks, data):
    place, normal, on, vertices, triangles = data
    by_name = dict(zip(refined["names"].astype(str), refined["cams"], strict=True))
    sizes = dict(zip(refined["names"].astype(str), refined["sizes"], strict=True))
    if len(config) != 3 or set(by_name) != {q["name"] for q in config}:
        raise ValueError("the three registered view names must match the input configuration")
    device = vertices.device
    rows, cols = np.indices(on.shape)
    holdout = ((rows // 12 + 2 * (cols // 12)) % 5) == 0
    result = []
    rng = np.random.default_rng(21)
    for view in config:
        name = view["name"]
        cam = np.asarray(by_name[name])
        with np.load(masks / (name + ".npz")) as mask:
            if tuple(mask["kind"].shape[::-1]) != tuple(sizes[name]):
                raise ValueError(f"{name}: use the panel dimensions of the registered camera")
            image, weight, kinds, _ = colour.sample(view["image"], mask, cam, place, normal, on, vertices, triangles,
                                                     exclude_lips=True)
        rotation = colour.cameras.rotation(torch.tensor(cam[:3], device=device)).cpu().numpy()
        eye = -cam[3:6] @ (np.diag([1, -1, -1]) @ rotation)
        ray = eye - place
        ray /= np.maximum(np.linalg.norm(ray, axis=-1, keepdims=True), 1e-9)
        facing = (normal * ray).sum(-1)
        cloth = ndimage.binary_erosion(kinds == colour.CLOTH, iterations=4) & (facing > 0.45)
        skin = (weight > 0.55) & (kinds == colour.SKIN) & (facing > 0.50)
        valid = (image.max(-1) < 0.97) & (image.min(-1) > 0.03)
        # The shirt anchor uses the broad lit areas and leaves out folds.
        cloth &= valid
        if cloth.sum() < 96:
            raise ValueError(f"{name}: too few unclipped visible shirt texels for the exposure anchor")
        cloth &= image.mean(-1) >= np.quantile(image.mean(-1)[cloth], 0.55)
        parts = []
        for good, count, limit in ((skin & valid, 4800, 384), (cloth, 900, 32)):
            groups = []
            for test in (~holdout, holdout):
                ids = np.flatnonzero(good & test)
                if len(ids) < limit:
                    raise ValueError(f"{name}: too few usable texels in a calibration split")
                indices = rng.choice(ids, min(len(ids), count), replace=False)
                groups.append(tuple(torch.as_tensor(a.reshape(-1, 3)[indices], dtype=torch.float32, device=device)
                                    for a in (normal, ray, image)))
            parts.append(groups)
        result.append(parts)
    return result


def reflect(table, unit_pigment):
    # Skin.table is indexed [blood, melanin]. Match shader texel-centre interpolation.
    uv = (unit_pigment * 2 - 1).reshape(1, 1, 1, 2)
    return F.grid_sample(table, uv, padding_mode="border", align_corners=True).reshape(3).exp()


def lighting(n, v, light, ambient, exposure, roughness, specular):
    nl = (n @ light).clamp_min(0)
    nv = (n * v).sum(-1).clamp_min(0.1)
    nh = (n * F.normalize(v + light, dim=-1)).sum(-1).clamp(0, 1)
    # Keep the lobe finite for very small roughness, and use the same Smith term as skin.slang.
    a2 = roughness ** 4
    d = 1 + (a2 - 1) * nh.square()
    g = 0.5 / (nl * (a2 + (1 - a2) * nv.square()).sqrt()
               + nv * (a2 + (1 - a2) * nl.square()).sqrt())
    shine = a2 / (torch.pi * d.square()) * g * nl
    return exposure * (ambient + (1 - ambient) * nl), exposure * (1 - ambient) * specular * shine


def fit(table, views, shirt, rough_start, fixed=None):
    device = table.device
    m = torch.tensor([-2.0, -0.6, rough_start, -2.0], device=device, requires_grad=fixed is None)
    start_axes = torch.stack([view[0][0][1].mean(0) for view in views])
    start_axes = F.normalize(start_axes + start_axes.new_tensor([0, 0.45, 0]), dim=-1)
    lights = torch.cat([start_axes, torch.zeros(len(views), 2, device=device)], 1).detach().requires_grad_()
    bounds = table.new_tensor(BOUND_LOW), table.new_tensor(BOUND_HIGH)
    optim = torch.optim.Adam([m, lights] if fixed is None else [lights], lr=0.035)

    def loss(split):
        rel = m.sigmoid() if fixed is None else fixed
        albedo = reflect(table, rel[:2])
        rough, spec = bounds[0] + (bounds[1] - bounds[0]) * rel[2:]
        ambient = 0.15 + 0.80 * lights[:, 3].sigmoid()
        exposure = lights[:, 4].exp()
        axes = F.normalize(lights[:, :3], dim=-1, eps=1e-6)
        losses = []
        for i, (skin_groups, cloth_groups) in enumerate(views):
            n, v, rgb = skin_groups[split]
            shade, gloss = lighting(n, v, axes[i], ambient[i], exposure[i], rough, spec)
            delta = (shade[:, None] * albedo + gloss[:, None]).clamp_min(1e-5).log() - rgb.log()
            # A dark transient shadow or projecting through a hair is not evidence for darker material.
            width = torch.where(delta > 0, 0.09, 0.15)
            face_loss = (width.square() * (torch.sqrt(1 + (delta / width).square()) - 1)).mean()
            n, v, rgb = cloth_groups[split]
            shade, _ = lighting(n, v, axes[i], ambient[i], exposure[i], rough, spec)
            cloth_loss = F.smooth_l1_loss((shirt * shade).log(), rgb.log().mean(1), beta=0.14)
            losses.append(face_loss + 0.5 * cloth_loss)
        score = torch.stack(losses).mean()
        return score, rel[:2], rough, spec, albedo, axes

    for _ in range(220):
        optim.zero_grad()
        score, _, rough, spec, _, axes = loss(0)
        # Weak priors make low-contrast views finite. Sensitivity is reported across different initializations.
        prior = 0.002 * (axes - start_axes).square().mean() + 0.0003 * ((rough - 0.45).square() + spec.square())
        (score + prior).backward()
        optim.step()
    with torch.no_grad():
        score, pigments, rough, spec, albedo, _ = loss(1)
        values = (float(score), pigments.cpu().numpy(), float(rough), float(spec), albedo.cpu().numpy())
    if not all(np.isfinite(x).all() for x in values):
        raise ValueError("non-finite inverse-rendering fit")
    return values


def main(keep, config_path, masks, checkout, output, report):
    begin = time.perf_counter()
    root, masks = Path(keep), Path(masks)
    model = Skin(checkout)
    package = colour.yrnb.read(root / "h2.yhuman")
    config = json.loads(Path(config_path).read_text(encoding="utf-8"))["views"]
    with np.load(root / "refined.npz") as refined:
        data, world = atlas(colour.yrnb.read(root / "pool.yhpool"), package, refined)
        views = observations(refined, config, masks, data)
    table = torch.tensor(np.moveaxis(model.table, -1, 0)[None].copy(), dtype=torch.float32, device=data[3].device)
    candidates = [fit(table, views, SHIRT, start) for start in (-2.0, 0.0, 2.0)]
    best = min(candidates, key=lambda result: result[0])
    old_grid = package["learned_grids"][0, ..., :2].view(np.float16).astype(float)
    old_pigment = (np.median(old_grid.reshape(-1, 2), axis=0) - model.LOW) / (model.HIGH - model.LOW)
    old_brdf = (np.array([0.45, 0.028]) - BOUND_LOW) / (np.subtract(BOUND_HIGH, BOUND_LOW))
    baseline = fit(table, views, SHIRT, 0.0, table.new_tensor(np.r_[old_pigment, old_brdf]).clamp(0, 1))

    def describe(result):
        err, unit_pigment, rough, spec, rgb = result
        log_p = model.LOW + unit_pigment * (model.HIGH - model.LOW)
        return dict(holdout_loss=err, log_pigment=log_p.tolist(), melanin_blood=np.exp(log_p).tolist(),
                    roughness=rough, specular_f0=spec, lab=lab(rgb).tolist())

    selected = describe(best)
    sensitivity = [describe(fit(table, views, shirt, 0.0)) | {"shirt_reflectance": shirt} for shirt in (0.70, 0.90)]
    np.savez_compressed(output, log_pigment=selected["log_pigment"], roughness=best[2], specular=best[3],
                        place_mm=world.astype(np.float32), on=data[2])
    Path(report).write_text(json.dumps(dict(selected=selected, baseline_proxy=describe(baseline),
                                            starts=[describe(q) for q in candidates], shirt_sensitivity=sensitivity,
                                            seconds=time.perf_counter() - begin),
                                       indent=2, allow_nan=False), encoding="utf-8")


if __name__ == "__main__":
    main(*sys.argv[1:])
