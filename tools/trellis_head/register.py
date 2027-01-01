"""GNM Head onto a generated mesh: pose, size, identity, then every vertex of the twice subdivided skin.

usage: python -I register.py align <gnm_head.npz> <mp_gnm.npz> <turned mesh.npz> <face_landmarker.task> <views folder> <views.json> <out folder>
       python -I register.py wrap <gnm_head.npz> <mp_gnm.npz> <views folder> <views.json> <out folder> <out refined .npz> [options json]
`align` finds the face landmarks on renders of the mesh, as mv_recon/view_inputs.py does for GNM, fits size, pose, identity and
expression to them, finds the camera of every picture and marks which part of the mesh is skin, hair or cloth (start.npz, target.npz).
`wrap` is a non-rigid ICP: the surface model, smoothing and step rule of mv_recon/refine.py, with point-to-plane and normal errors
against the mesh in place of the normals of a picture. Skin follows the mesh; where hair covers it, the head only has to stay inside.
Edges of lids, lips and nostrils still follow the front picture: the mesh has eyeballs and lids in one piece.
Output: the contract of docs/experiments/mv_surface/LOG.md, section 4. Everything written is local data.
"""
from __future__ import annotations

import json
import os
import sys
import time

import numpy as np
import torch
from scipy import ndimage
from scipy.spatial import cKDTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "mv_recon")]
import cameras  # noqa: E402
import gnm  # noqa: E402
import raster  # noqa: E402
import refine  # noqa: E402
import view_inputs  # noqa: E402
from portrait_view import LIDS  # noqa: E402

CORNERS_MM = 89.0  # distance of the outer corners of the eyes; a picture has no size
SKIN, HAIR, CLOTH = 2, 1, 3


def similarity(a, b, w):
    """Size, rotation, move with b ~ s R a + t."""
    ca, cb = (a * w[:, None]).sum(0) / w.sum(), (b * w[:, None]).sum(0) / w.sum()
    u, d, v = np.linalg.svd(((b - cb) * w[:, None]).T @ (a - ca))
    flip = np.diag([1, 1, np.sign(np.linalg.det(u @ v))])
    r = u @ flip @ v
    s = (d * np.diag(flip)).sum() / (w * ((a - ca) ** 2).sum(1)).sum()
    return s, r, cb - s * r @ ca


def camera_for(points, px, weight, size, prior=0.15):
    """Camera (7 numbers of cameras.py) that shows 3D landmarks at pixels."""
    best = None
    points, px, weight = (torch.tensor(a, dtype=cameras.D).cuda() for a in (points, px, weight))
    for yaw in (-80, -50, 0, 50, 80):
        x = torch.zeros(7, dtype=cameras.D).cuda()
        x[1], x[3:6] = np.radians(yaw), torch.tensor([0.0, 0.27, 1.6], dtype=cameras.D)
        k = 1.6 / (3.54 * size[1])

        def f(c):
            e = (cameras.project(c, points, size)[0] - px) * k * 1e3
            return torch.cat([cameras.robust(e * weight[:, None], 4.0).reshape(-1), c[6:] / prior])
        x = cameras.solve(f, x, 60)
        cost = float((f(x) ** 2).sum())
        if best is None or cost < best[0]:
            best = cost, x
    return best[1].cpu().numpy()


def part_of(x, normal, tri, cams, folder, names):
    """What the pictures show at every vertex: 0 unknown, 1 hair, 2 skin, 3 cloth; and whether it lies in an opening of the eyes."""
    score, eye = np.zeros((len(x), 4)), np.zeros(len(x), bool)
    xt, tt = torch.tensor(x, dtype=torch.float32).cuda(), torch.tensor(tri).cuda()
    for name, cam in zip(names, cams):
        d = np.load(f"{folder}/{name}.npz")
        h, w = d["kind"].shape
        k = 1024 / h
        size = (round(w * k), 1024)
        c = torch.tensor(cam, dtype=torch.float32).cuda()
        xy, z = cameras.project(c, xt, size)
        hit = raster.rasterize(xy, z, tt, size[1], size[0])
        depth = torch.full(hit.shape, 9.0).cuda()
        cell, t, b = raster.pixels(hit, xy, z, tt)
        depth[cell[:, 0], cell[:, 1]] = raster.interpolate(z[:, None], t, b)[:, 0]
        xy, z, depth = xy.cpu().numpy(), z.cpu().numpy(), ndimage.maximum_filter(depth.cpu().numpy(), 3)
        i = np.floor(xy).astype(int)
        inside = (i[:, 0] >= 0) & (i[:, 1] >= 0) & (i[:, 0] < size[0]) & (i[:, 1] < size[1])
        i = np.clip(i, 0, [size[0] - 1, size[1] - 1])
        centre = -cam[3:6] @ (cameras.FLIP.cpu().numpy() @ cameras.rotation(torch.tensor(cam[:3], dtype=cameras.D).cuda()).cpu().numpy())
        ray = centre - x
        facing = (ray / np.linalg.norm(ray, axis=1)[:, None] * normal).sum(1)
        seen = inside & (z < depth[i[:, 1], i[:, 0]] + 0.002) & (facing > 0.15)
        kind = d["kind"][np.clip((i[:, 1] / k).astype(int), 0, h - 1), np.clip((i[:, 0] / k).astype(int), 0, w - 1)]
        for c in (HAIR, SKIN, CLOTH):
            score[:, c] += seen * (kind == c) * facing ** 2
        if name == names[0]:
            from PIL import Image, ImageDraw
            im = Image.new("L", size)
            for ring in (LIDS[:16], LIDS[16:]):
                ImageDraw.Draw(im).polygon([tuple(p * k) for p in d["landmarks"][ring, :2]], fill=255)
            grown = ndimage.binary_dilation(np.asarray(im) > 0, iterations=2)
            eye = seen & grown[i[:, 1], i[:, 0]]
    best = score.argmax(1)
    return np.where(score.max(1) > 0.01, best, 0).astype("u1"), eye


def align(model, map_path, mesh, task, folder, config, out):
    os.makedirs(out, exist_ok=True)
    head = gnm.Head(model)
    m = np.load(mesh)
    own = m["n"][:, [0, 2, 1]] * np.array([1, 1, -1], "f4")
    x, tri = m["v"][:, [0, 2, 1]].astype(float) * [1, 1, -1], m["f"].astype(np.int64)  # z up, front at -y -> y up, front at z
    shown = tri[m["seen"]]
    x *= 0.26  # about the size of a head, for the pictures the detector sees
    top = x[:, 1].max()
    tone = np.full((len(x), 3), [0.80, 0.62, 0.52])
    at, bary, spread, ok = view_inputs.surface_map(x, shown, tone, np.ones(len(shown), bool), task, [0.0, top - 0.115, 0.02])
    marks = (x[shown[at]] * bary[..., None]).sum(1)
    g = np.load(map_path)
    of = lambda v: (v[g["ids"]] * g["bary"][..., None]).sum(1)  # noqa: E731
    w = ok * g["ok"] / (1 + (spread * 1e3) ** 2 + (g["spread"] * 1e3) ** 2)
    w[cameras.OVAL] *= 0.1
    w[cameras.BROW] *= 0.2
    keep = [i for i, n in enumerate(head.expression_names) if not n.startswith("tongue")]
    basis = np.concatenate([head.identity, head.expression[keep]]).astype(float)
    bm = (basis[:, g["ids"]] * g["bary"][None, ..., None]).sum(2)
    ridge = np.r_[np.full(len(head.identity), 1.0), np.full(len(keep), 4.0)]
    k = np.zeros(len(basis))
    for _ in range(30):
        v = of(head.v) + np.tensordot(k, bm, 1)
        s, r, t = similarity(marks, v, w)
        want = s * marks @ r.T + t - of(head.v)
        a = (bm * (1e3 * np.sqrt(w))[None, :, None]).reshape(len(bm), -1).T
        k = np.linalg.solve(a.T @ a + np.diag(ridge), a.T @ (want * (1e3 * np.sqrt(w))[:, None]).reshape(-1))
    v = head.v + np.tensordot(k, basis, 1)
    err = 1e3 * np.linalg.norm(s * marks @ r.T + t - of(v), axis=1)[w > np.median(w)]
    size = CORNERS_MM * 1e-3 / np.linalg.norm(of(v)[33] - of(v)[263])
    x, marks = size * (s * x @ r.T + t), size * (s * marks @ r.T + t)
    print("landmarks: %d, left after identity %.2f mm median, %.2f at 90 %%; cube edge %.1f mm" % ((w > 0).sum(), np.median(err), np.quantile(err, 0.9), size * s * 260))
    data = json.load(open(config, encoding="utf-8"))["views"]
    names = [q["name"] for q in data]
    from PIL import Image
    sizes = [Image.open(q["image"]).size for q in data]
    n = own @ r.T
    nm = (n[shown[at]] * bary[..., None]).sum(1)
    cams = []
    for name, q in zip(names, sizes):
        px = np.load(f"{folder}/{name}.npz")["landmarks"][:468, :2]
        side = {"left": nm[:, 0] < 0.1, "right": nm[:, 0] > -0.1}.get(name, np.ones(468, bool))  # the left panel shows the right cheek of the person
        cam = camera_for(marks, px, np.where(side, np.sqrt(w), 0), q)
        drawn = cameras.project(torch.tensor(cam).cuda(), torch.tensor(marks).cuda(), q)[0].cpu().numpy()
        e = np.linalg.norm(drawn - px, axis=1)[side & (w > np.median(w))]
        print(name, cameras.describe(torch.tensor(cam)), "landmarks off by %.1f px median" % np.median(e))
        cams.append(cam)
    part, eye = part_of(x, n, shown, cams, folder, names)
    print("mesh parts:", {a: round(float((part == b).mean()), 3) for a, b in (("unknown", 0), ("hair", 1), ("skin", 2), ("cloth", 3))})
    e = np.zeros(len(head.expression_names))
    e[keep] = k[len(head.identity):]
    np.savez(f"{out}/start.npz", vertices=v * size, identity=k[:len(head.identity)], expression=e, scale=size, cams=np.stack(cams), sizes=np.array(sizes), names=names)
    np.savez(f"{out}/target.npz", x=x.astype("f4"), n=n.astype("f4"), tri=tri.astype("i4"), part=part, eye=eye, marks=marks, marks_w=w, size=size * s * 0.26,
             turn=r, move=size * t)


OPTIONS = {"normal": 0.0, "outline": 0.0, "outline_back": 0.0, "landmark": 0.02, "lids": 0.15, "nostrils": 0.3, "steps": [0, 420], "smooth": [1.0, 0.6, 1.2],
           "size_mm": [0.004, 0.02, 0.1], "mirror": 0.0, "spread": [60.0, 20.0, 8.0], "prior": 0.002, "expression": 0.02,
           "icp": 1.0, "icp_normal": 0.6, "reach_mm": [12.0, 1.5], "hair_gap_mm": 5.0, "inside": 0.3, "every": 8, "touch": 0.15}


class Wrap(refine.Problem):
    def __init__(self, *args):
        super().__init__(*args)
        o = self.o
        t = np.load(o["target"])
        part, tri = t["part"], t["tri"]
        skin = (part == SKIN) & ~t["eye"]
        rim = np.zeros(len(part), bool)  # skin next to something else: what lies beyond it has its nearest point here
        mixed = tri[skin[tri].any(1) & ~skin[tri].all(1)]
        rim[mixed.reshape(-1)] = True
        keep = np.nonzero(skin)[0]
        self.skin_tree, self.skin = cKDTree(t["x"][keep]), [torch.tensor(a).cuda() for a in (t["x"][keep], t["n"][keep], rim[keep])]
        rest = np.nonzero(part != CLOTH)[0]
        self.all_tree, self.all = cKDTree(t["x"][rest]), [torch.tensor(a).cuda() for a in (t["x"][rest], t["n"][rest], part[rest] == SKIN)]
        # Inside of eyes, mouth and nostrils has no partner on the mesh; neither have the lids next to the eyeball.
        self.count_step, self.total = 0, o["steps"][1]

    def more(self, x, n):
        """Point-to-plane and normal error of the skin against the mesh, and the head under the hair held inside it."""
        o, k = self.o, self.count_step
        share = min(1, k / (0.6 * self.total))
        reach = 1e-3 * (o["reach_mm"][0] * (1 - share) + o["reach_mm"][1] * share)
        if k % o["every"] == 0:
            p = x.detach().cpu().numpy()
            d, i = self.skin_tree.query(p, distance_upper_bound=max(reach, 1e-3), workers=-1)
            self.pair, far = torch.tensor(np.where(np.isfinite(d), i, 0)).cuda(), torch.tensor(~np.isfinite(d)).cuda()
            ok = ~far & ~self.skin[2][self.pair] & ~self.hidden & ((n.detach() * self.skin[1][self.pair]).sum(1) > 0.5)
            self.good = ok.float()
            d, j = self.all_tree.query(p, workers=-1)
            self.near = torch.tensor(j).cuda()
            self.under = (~self.hidden & ~ok & ~self.all[2][self.near]).float()
        self.count_step += 1
        q, m = self.skin[0][self.pair], self.skin[1][self.pair]
        gap = 1e3 * ((x - q) * m).sum(1)
        slide = 1e3 * ((x - q) - ((x - q) * m).sum(1, keepdim=True) * m)
        plane = (self.good * (torch.sqrt(gap ** 2 + 0.01) + 0.02 * (slide ** 2).sum(1).clamp_max(25))).sum() / self.good.sum().clamp_min(1)
        bent = (self.good * (2 - 2 * (n * m).sum(1)).clamp_min(0)).sum() / self.good.sum().clamp_min(1)
        out = 1e3 * ((x - self.all[0][self.near]) * self.all[1][self.near]).sum(1)
        over = (self.under * torch.relu(out + o["hair_gap_mm"])).sum() / self.under.sum().clamp_min(1)
        if k % 60 == 0:
            g = gap[self.good > 0].detach().abs()
            print("  mesh: pairs %.0f %%, gap mm median %.3f, 90 %% %.3f, normal %.1f deg, over the hair %.2f mm" % (
                100 * float(self.good.mean()), float(g.median()), float(g.quantile(0.9)) if len(g) < 1.6e7 else 0, float(torch.rad2deg(torch.sqrt(bent.detach()))), float(over.detach())), flush=True)
        return o["icp"] * plane + o["icp_normal"] * bent + o["inside"] * over

    def measure(self, x):
        """Distance of the finished skin to the mesh, mm, where the mesh shows skin."""
        d = torch.tensor(x).cuda()
        n = raster.vertex_normals(d, self.tris[2])
        _, i = self.skin_tree.query(x, distance_upper_bound=0.006, workers=-1)
        ok = torch.tensor(i < len(self.skin[0])).cuda() & ~self.hidden
        i = torch.tensor(np.minimum(i, len(self.skin[0]) - 1)).cuda()
        ok &= ~self.skin[2][i] & ((n * self.skin[1][i]).sum(1) > 0.3)
        gap = (1e3 * ((d - self.skin[0][i]) * self.skin[1][i]).sum(1)).abs()[ok]
        deg = torch.rad2deg(torch.arccos((n * self.skin[1][i]).sum(1).clamp(-1, 1)))[ok]
        return {"share_of_skin": round(float(ok.float().mean()), 3), "gap_mm": [round(float(torch.quantile(gap, q)), 3) for q in (0.5, 0.9, 0.99)],
                "normal_deg": [round(float(torch.quantile(deg, q)), 2) for q in (0.5, 0.9)]}


def wrap(model, map_path, folder, config, place, out, options="{}"):
    o = {**refine.OPTIONS, **OPTIONS, **json.loads(options), "target": f"{place}/target.npz"}
    begin = time.time()
    p = Wrap(model, map_path, folder, config, f"{place}/start.npz", o)
    with torch.no_grad():
        before = p.measure(p.surface(p.w, p.e, p.d)[2].cpu().numpy())
    p.run(o["steps"][1], True)
    with torch.no_grad():
        x0, _, x = p.surface(p.w, p.e, p.d)
        plain = p.surface(p.w, p.e, [torch.zeros_like(d) for d in p.d])[2]
        report = {"before": before, "after": p.measure(x.cpu().numpy()), "seconds": round(time.time() - begin, 1)}
        x0, x = (q + torch.tensor(c, dtype=torch.float32).cuda() for q, c in ((x0, p.extra[0]), (x, p.extra[2])))
        e = np.zeros(len(p.head.expression_names))
        e[p.keep] = p.e.cpu().numpy()
        np.savez(out, x=x.cpu().numpy(), x0=x0.cpu().numpy(), plain=plain.cpu().numpy(), identity=p.w.cpu().numpy(), expression=e, cams=p.cams.cpu().numpy(), sizes=p.sizes,
                 names=[v.name for v in p.views], scale=p.scale, eyes=p.eyes(p.w).cpu().numpy(), tris=p.tris[2].cpu().numpy(),
                 **{f"d{k}": d.cpu().numpy() for k, d in enumerate(p.d)}, report=json.dumps(report))
    print(json.dumps(report))


if __name__ == "__main__":
    {"align": align, "wrap": wrap}[sys.argv[1]](*sys.argv[2:])
