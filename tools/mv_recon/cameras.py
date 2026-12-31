"""Do the portraits show one rigid head? Cameras, one shared shape and what no shape can explain.

usage: python -I cameras.py <gnm_head.npz> <mp_gnm.npz> <views folder> <views.json> <out .npz>
Three fits to the same landmarks, all with a free focal length per picture (prior 85 mm on full frame):
  rigid   free 3D points (bundle adjustment): the rest is disagreement between the pictures, whatever the shape is
  model   GNM identity (253 numbers) and expression shared by all pictures
  single  the model for each picture alone, compared as shapes
Lengths are mm at the scale of the person's eyes (outer corners as in views.json "eye_corner_mm", default 89).
"""
from __future__ import annotations

import json
import os
import sys

import numpy as np
import torch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gnm  # noqa: E402

OVAL = [10, 338, 297, 332, 284, 251, 389, 356, 454, 323, 361, 288, 397, 365, 379, 378, 400, 377, 152, 148, 176, 149, 150, 136, 172, 58, 132, 93, 234,
        127, 162, 21, 54, 103, 67, 109]
BROW = [70, 63, 105, 66, 107, 46, 53, 52, 65, 55, 300, 293, 334, 296, 336, 276, 283, 282, 295, 285]
D = torch.float64
FLIP = torch.diag(torch.tensor([1.0, -1.0, -1.0], dtype=D)).cuda()  # camera: x right, y down, z forward


def rotation(w):
    a = torch.sqrt((w * w).sum() + 1e-18)
    k = w / a
    o = torch.zeros((), dtype=w.dtype, device=w.device)
    x = torch.stack([torch.stack([o, -k[2], k[1]]), torch.stack([k[2], o, -k[0]]), torch.stack([-k[1], k[0], o])])
    return torch.eye(3, dtype=w.dtype, device=w.device) + torch.sin(a) * x + (1 - torch.cos(a)) * x @ x


def project(cam, x, size):
    """cam: rotation vector, translation (m), ln(focal / 3.54 picture heights). Returns px and depth."""
    p = x @ (FLIP.to(x) @ rotation(cam[:3])).T + cam[3:6]
    f = 3.54 * size[1] * torch.exp(cam[6])
    return torch.stack([f * p[:, 0] / p[:, 2] + size[0] / 2, f * p[:, 1] / p[:, 2] + size[1] / 2], 1), p[:, 2]


def solve(residual, x, steps=40, damp=1e-3):
    """Levenberg-Marquardt with a robust weight already inside `residual`."""
    r = residual(x)
    cost = (r * r).sum()
    for _ in range(steps):
        j = torch.func.jacfwd(residual)(x)
        a, g = j.T @ j, j.T @ r
        for _ in range(8):
            step = torch.linalg.solve(a + damp * torch.diag(a.diagonal() + 1e-9), -g)
            r2 = residual(x + step)
            c2 = (r2 * r2).sum()
            if c2 < cost:
                break
            damp *= 5
        else:
            return x
        gain = (cost - c2) / cost
        x, r, cost, damp = x + step, r2, c2, max(damp * 0.3, 1e-9)
        if gain < 1e-6:
            break
    return x


def robust(r, c=2.5):
    s = (r * r).sum(-1, keepdim=True) / c ** 2
    return r * torch.sqrt((torch.log1p(s) + 1e-9) / (s + 1e-9))


class Landmarks:
    def __init__(self, head, map_path, folder, names, sizes, drop=()):
        m = np.load(map_path)
        self.ids = torch.tensor(m["ids"]).cuda()
        self.bary = torch.tensor(m["bary"], dtype=D).cuda()
        self.size = sizes
        spread = np.clip(m["spread"], 0.0004, 0.02)
        self.px, self.weight = [], []
        self.metre = [1.6 / (3.54 * s[1]) for s in sizes]
        x = (head.v[m["ids"]] * m["bary"][..., None]).sum(1)
        t = gnm.triangles(head.quads)
        e = np.cross(head.v[t[:, 1]] - head.v[t[:, 0]], head.v[t[:, 2]] - head.v[t[:, 0]])
        n = np.zeros_like(head.v)
        for k in range(3):
            np.add.at(n, t[:, k], e)
        n = (n[m["ids"]] * m["bary"][..., None]).sum(1)
        self.normal = torch.tensor(n / np.linalg.norm(n, axis=1)[:, None], dtype=D).cuda()
        self.rest = torch.tensor(x, dtype=D).cuda()
        for name in names:
            d = np.load(f"{folder}/{name}.npz")
            self.px.append(torch.tensor(d["landmarks"][:468], dtype=D).cuda())
            w = 1 / np.sqrt(0.0008 ** 2 + (0.7 * spread) ** 2)  # per metre
            w[OVAL] *= 0.15
            w[BROW] *= 0.2
            self.weight.append(torch.tensor(w, dtype=D).cuda())

    def points(self, v):
        return (v[self.ids] * self.bary[..., None]).sum(1)

    def visible(self, cam, limit=0.2):
        n = self.normal @ (FLIP @ rotation(cam[:3])).T
        ray = self.rest @ (FLIP @ rotation(cam[:3])).T + cam[3:6]
        return -(n * torch.nn.functional.normalize(ray, dim=1)).sum(1) > limit

    def error(self, k, cam, points):
        """Error in metres. One fixed factor per picture: with the depth of the point a smaller head would look like a better fit."""
        return (project(cam, points, self.size[k])[0] - self.px[k]) * self.metre[k]


def start_camera(lm, k):
    """Pose from the visible landmarks of the mean head: best of several yaws."""
    best = None
    for yaw in (-70, -45, 0, 45, 70):
        x = torch.zeros(7, dtype=D).cuda()
        x[1] = np.radians(yaw)
        x[3:6] = torch.tensor([0.0, 0.27, 1.6], dtype=D)
        vis = lm.visible(x).double()

        def f(c):
            return torch.cat([(lm.error(k, c, lm.rest) * (lm.weight[k] * vis)[:, None] * 0.2).reshape(-1), c[6:] / 0.15])
        x = solve(f, x, 40)
        vis = lm.visible(x).double()
        e = (lm.error(k, x, lm.rest).norm(dim=1) * vis).sum() / vis.sum() + 0.02 * (vis.sum() < 120)
        if best is None or e < best[0]:
            best = (e, x)
    z = project(best[1], lm.rest, lm.size[k])[1]
    lm.metre[k] = float(z[lm.visible(best[1])].mean() / (3.54 * lm.size[k][1] * torch.exp(best[1][6])))
    return best[1]


def fit(head, lm, use, cams, rounds=3, prior=0.55, expression=1.6):
    """Shared identity and expression. Returns cameras, coefficients."""
    basis_i = torch.tensor(head.identity, dtype=D).cuda()
    keep = [i for i, n in enumerate(head.expression_names) if not n.startswith("tongue")]
    basis_e = torch.tensor(head.expression[keep], dtype=D).cuda()
    bi = (basis_i[:, lm.ids] * lm.bary[None, ..., None]).sum(2)
    be = (basis_e[:, lm.ids] * lm.bary[None, ..., None]).sum(2)
    # The first 40 directions of what the expressions can do at the landmarks are enough.
    u = torch.linalg.svd(be.reshape(len(be), -1), full_matrices=False)[0][:, :40].T
    be = torch.einsum("kn,nlc->klc", u, be)
    ni, ne, nc = len(bi), 40, 7 * len(use)
    x = torch.cat([cams[k] for k in use] + [torch.zeros(ni + ne, dtype=D).cuda()])
    for _ in range(rounds):
        vis = [lm.visible(x[7 * i:7 * i + 7]).double() for i in range(len(use))]

        def f(y):
            p = lm.rest + torch.tensordot(y[nc:nc + ni], bi, 1) + torch.tensordot(y[nc + ni:], be, 1)
            out = [robust(lm.error(k, y[7 * i:7 * i + 7], p) * (lm.weight[k] * vis[i])[:, None]).reshape(-1) for i, k in enumerate(use)]
            out += [y[nc:nc + ni] * prior, y[nc + ni:] * expression * 2] + [y[7 * i + 6:7 * i + 7] / 0.12 for i in range(len(use))]
            return torch.cat(out)
        x = solve(f, x, 25)
    e = torch.zeros(len(head.expression_names), dtype=D).cuda()
    e[keep] = x[nc + ni:] @ u
    return {k: x[7 * i:7 * i + 7] for i, k in enumerate(use)}, x[nc:nc + ni], e


def shape(head, w, e):
    return head.v + np.tensordot(w.cpu().numpy(), head.identity.astype(float), 1) + np.tensordot(e.cpu().numpy(), head.expression.astype(float), 1)


def describe(cam):
    from scipy.spatial.transform import Rotation
    y = Rotation.from_matrix(rotation(cam[:3]).cpu().numpy()).as_euler("yxz", degrees=True)
    return {"yaw_pitch_roll": [round(float(v), 1) for v in y], "focal_heights": round(float(3.54 * torch.exp(cam[6])), 2),
            "distance_m": round(float(cam[5]), 2)}


def mm(e, vis, scale):
    e = (e.norm(dim=1)[vis] * 1e3 * scale).cpu().numpy()
    return {"mean": round(float(e.mean()), 2), "median": round(float(np.median(e)), 2), "p90": round(float(np.quantile(e, 0.9)), 2), "points": len(e)}


def rigid(lm, cams, use, scale, inner):
    """Bundle adjustment with a free point per landmark that at least two pictures see."""
    vis = torch.stack([lm.visible(cams[k], 0.3) for k in use]) & inner
    pick = vis.sum(0) >= 2
    v = vis[:, pick].double()
    n = int(pick.sum())
    p0 = lm.rest[pick]
    x = torch.cat([torch.cat([cams[k] for k in use]), torch.zeros(3 * n, dtype=D).cuda()])

    def errors(y):
        p = p0 + y[7 * len(use):].reshape(-1, 3)
        out = []
        for i, k in enumerate(use):
            uv = project(y[7 * i:7 * i + 7], p, lm.size[k])[0]
            out.append((uv - lm.px[k][pick]) * lm.metre[k] * v[i][:, None])
        return out

    def f(y):  # 25 mm of freedom around the mean head only fixes scale and place
        return torch.cat([1e3 * e.reshape(-1) for e in errors(y)] + [y[7 * len(use):] / 0.025, *[y[7 * i + 6:7 * i + 7] / 0.12 for i in range(len(use))]])
    x = solve(f, x, 30)
    return {i: mm(e, v[i] > 0, scale) for i, e in enumerate(errors(x))}, {k: x[7 * i:7 * i + 7] for i, k in enumerate(use)}


def main(model, map_path, folder, config, out):
    head = gnm.Head(model)
    data = json.load(open(config, encoding="utf-8"))
    names = [v["name"] for v in data["views"]]
    from PIL import Image
    sizes = [Image.open(v["image"]).size for v in data["views"]]
    lm = Landmarks(head, map_path, folder, names, sizes)
    inner = torch.ones(468, dtype=torch.bool).cuda()
    inner[OVAL + BROW] = False
    cams = {k: start_camera(lm, k) for k in range(len(names))}
    use = list(range(len(names)))
    cams, w, e = fit(head, lm, use, cams)
    v = shape(head, w, e)
    corners = lm.points(torch.tensor(v, dtype=D).cuda())
    scale = data.get("eye_corner_mm", 89.0) * 1e-3 / float((corners[33] - corners[263]).norm())
    report = {"scale_to_mm": round(scale, 4), "views": {}}
    p = lm.points(torch.tensor(v, dtype=D).cuda())
    for k in use:
        report["views"][names[k]] = {**describe(cams[k]), "model_mm": mm(lm.error(k, cams[k], p), lm.visible(cams[k]) & inner, scale)}
    r, free = rigid(lm, cams, use, scale, inner)
    for i, k in enumerate(use):
        report["views"][names[k]]["rigid_mm"] = r[i]
        report["views"][names[k]]["rigid_pose"] = describe(free[k])
    for a in use:
        for b in use:
            if a < b:
                pair, _ = rigid(lm, cams, [a, b], scale, inner)
                report.setdefault("rigid_pairs_mm", {})[f"{names[a]}+{names[b]}"] = [pair[0], pair[1]]
    alone = {}
    for k in use:
        c, wk, ek = fit(head, lm, [k], cams)
        report["views"][names[k]]["alone_mm"] = mm(lm.error(k, c[k], lm.points(torch.tensor(shape(head, wk, ek), dtype=D).cuda())), lm.visible(c[k]) & inner, scale)
        alone[names[k]] = wk.cpu().numpy()
    report["identity_rms"] = round(float((w ** 2).mean().sqrt()), 3)
    report["expression_rms"] = round(float((e ** 2).mean().sqrt()), 3)
    np.savez(out, vertices=v * scale, identity=w.cpu().numpy(), expression=e.cpu().numpy(), scale=scale,
             cams=np.stack([torch.cat([c[:3], c[3:6] * scale, c[6:]]).cpu().numpy() for c in (cams[k] for k in use)]), sizes=np.array(sizes), names=names,
             report=json.dumps(report))
    print(json.dumps(report, indent=1))


if __name__ == "__main__":
    main(*sys.argv[1:])
