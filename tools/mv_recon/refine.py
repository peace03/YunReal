"""Inverse rendering of the head: moves cameras, GNM identity and then every vertex of the twice subdivided skin until its
normals and outline agree with all portraits at once.

usage: python -I refine.py <gnm_head.npz> <mp_gnm.npz> <views folder> <views.json> <cameras.npz> <out .npz> [options json]
The idea follows Skullptor (multi-view normals into a differentiable renderer); the code is our own, on raster.py.
Shape = subdivide(subdivide(GNM(identity, expression) + d0) + d1) + d2: coarse offsets move wide areas in one step, which
does the work of a preconditioner. A smooth tilt per picture takes up the slow error of single-picture normals.
Prints the normal angle error and the silhouette IoU per picture before and after. Outputs are local data.
"""
from __future__ import annotations

import json
import os
import sys
import time

import numpy as np
import torch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cameras  # noqa: E402
import gnm  # noqa: E402
import raster  # noqa: E402
from portrait_view import LIDS, LIPS, NOSTRILS, View, nostril_holes  # noqa: E402
from surface_steps import EvenAdam, Spread, WidePull, laplacian, mirrored, sparse, spread_matrix  # noqa: E402

F = torch.float32
OPTIONS = {
    "steps": [220, 520], "size": 1024, "hair_mm": {"top": 9.0, "side": 4.5}, "prior": 0.004, "expression": 0.05, "normal": 1.0, "outline": 0.35, "outline_back": 0.2,
    "landmark": 0.05, "lids": 0.25, "smooth": [2.0, 1.5, 3.0], "size_mm": [0.02, 0.05, 0.2], "mirror": 0.3, "spread": [100.0, 30.0, 12.0], "hair_slack_mm": 4.0, "slack_mm": [0.05, 0.45], "pull_mm": [8.0, 4.0], "rate_mm": [0.15, 0.08, 0.04], "touch": 0.3, "hair_normal": 0.08, "plain_mm": 3.0, "tilt": 1.0, "warp": 0.08, "fine_from_doubt": 1, "eye_gap_mm": 0.10, "ball_mm": 11.83, "loose": 0.8, "nostrils": 0.4,
    "weights": {},
}


class Problem:
    def __init__(self, model, map_path, folder, config, start, o):
        self.o = o
        self.head = head = gnm.Head(model)
        s = np.load(start)
        self.scale = float(s["scale"])
        names = [str(n) for n in s["names"]]
        data = {v["name"]: v for v in json.load(open(config, encoding="utf-8"))["views"]}
        ids = head.skin_ids
        self.base = torch.tensor(head.v[ids] * self.scale, dtype=F).cuda()
        self.bi = torch.tensor(head.identity[:, ids] * self.scale, dtype=F).cuda().reshape(253, -1)
        keep = [i for i, n in enumerate(head.expression_names) if not n.startswith("tongue")]
        self.keep = keep
        self.be = torch.tensor(head.expression[keep][:, ids] * self.scale, dtype=F).cuda().reshape(len(keep), -1)
        eye_ids = {k: np.nonzero(head.groups[k] & head.groups["scleras"])[0] for k in ("left_eye", "right_eye")}
        self.eye = {k: (torch.tensor(head.v[i] * self.scale, dtype=F).cuda(), torch.tensor(head.identity[:, i] * self.scale, dtype=F).cuda()) for k, i in eye_ids.items()}
        self.w = torch.tensor(s["identity"], dtype=F).cuda()
        self.e = torch.tensor(s["expression"][keep], dtype=F).cuda()
        self.cams = torch.tensor(s["cams"], dtype=F).cuda()
        self.sizes = s["sizes"]
        levels = head.levels(2)
        self.step = [sparse(gnm.carry_matrix(l)) for l in levels]
        quads = [head.skin_quads, levels[0].fine_q, levels[1].fine_q]
        self.tris = [torch.tensor(gnm.triangles(q)).cuda() for q in quads]
        rest = [head.v[ids]]
        for l in levels:
            rest.append(l.carry(rest[-1]))
        self.count = [len(r) for r in rest]
        edges = [np.unique(np.sort(np.concatenate([q[:, [0, 1]], q[:, [1, 2]], q[:, [2, 3]], q[:, [3, 0]]]), 1), axis=0) for q in quads]
        self.lap = [sparse(laplacian(e, n)) for e, n in zip(edges, self.count)]
        self.spread = [sparse(spread_matrix(e, n, k)) for e, n, k in zip(edges, self.count, o["spread"])]
        # An outline or a landmark pulls single lines and points of the skin: wide parts must answer, or they leave ridges and spikes.
        self.pull = [sparse(spread_matrix(edges[l], self.count[l], (o["pull_mm"][k] / m) ** 2)) for k, (l, m) in enumerate(((2, 0.75), (0, 3.0)))]
        self.mirror = [torch.tensor(mirrored(r)[0]).cuda() for r in rest]
        self.edges, self.faces = raster.edges_of(self.tris[2])
        m = np.load(map_path)
        to = head.to_skin[m["ids"]]
        self.lm_ok = torch.tensor((to >= 0).all(1)).cuda()
        self.lm_ids, self.lm_bary = torch.tensor(np.maximum(to, 0)).cuda(), torch.tensor(m["bary"], dtype=F).cuda()
        self.lm_edge = torch.zeros(468, dtype=torch.bool).cuda()
        self.lm_edge[LIDS] = True
        edge_ids, edge_bary = gnm.on_lid_edge(head, m["ids"], m["bary"], LIDS)
        self.lm_ids[LIDS], self.lm_bary[LIDS] = torch.tensor(edge_ids).cuda(), torch.tensor(edge_bary, dtype=F).cuda()
        w = 1 / (0.8 + 0.7 * np.clip(m["spread"] * 1e3, 0.4, 20))
        w[LIDS] = 1 / 1.5
        w[cameras.OVAL] *= 0.05
        w[cameras.BROW] = 0
        self.lm_weight = torch.tensor(w, dtype=F).cuda()
        lm = cameras.Landmarks(head, map_path, folder, names, [tuple(x) for x in self.sizes])
        self.views, self.lm_vis = [], []
        for i, n in enumerate(names):
            cam = self.cams[i].double()
            f = 3.54 * o["size"] * float(torch.exp(cam[6]))
            v = View(folder, n, o["size"], o, 1e3 * (float(cam[5]) - 0.09) / f)
            v.mm = 1e3 * (float(cam[5]) - 0.09) / f
            v.gain = float(data[n].get("weight", 1.0))
            self.views.append(v)
            c = cam.clone()
            c[3:6] /= self.scale
            self.lm_vis.append(lm.visible(c, 0.25).float())
        hidden = (~head.skin_group("skin_exterior")).astype(float)[:, None]  # linings of eyes, mouth and nostrils
        canal, way = gnm.nostril_canals(head, map_path)
        extra = (canal[:, None] * way + gnm.bust(head)) * self.scale
        self.extra = [extra]
        for l in levels:
            hidden, extra = l.carry(hidden), l.carry(extra)
            self.extra.append(extra)
        hidden = hidden[:, 0]
        self.hidden = torch.tensor(hidden > 0.5).cuda()
        # Lid margin: where the skin outside meets the lining of the socket.
        socket, outer = head.skin_group("eye_sockets").astype(float), head.skin_group("skin_exterior").astype(float)
        for l in levels:
            socket, outer = (l.carry(a.reshape(-1, 1))[:, 0] for a in (socket, outer))
        self.margin = torch.tensor(np.nonzero((socket > 0.35) & (outer > 0.35))[0]).cuda()
        # Rim of the nostrils: between the first and the second ring of faces outside the pocket.
        rim = gnm.nostril_ring(head, 1).astype(float)
        for l in levels:
            rim = l.carry(rim.reshape(-1, 1))[:, 0]
        self.rim = torch.tensor(np.nonzero(np.abs(rim - 0.5) < 0.2)[0]).cuda()
        table, edge, both = nostril_holes(data[names[0]]["image"], self.views[0].points.cpu().numpy(), o["size"])
        self.holes = (torch.tensor(table, dtype=F).cuda(), torch.tensor(edge, dtype=F).cuda()) if both else None
        # Lids, nostrils and lips have forms of 1 to 2 mm: there the surface may bend more easily.
        with torch.no_grad():
            x0, x1, x2 = self.surface(self.w, self.e, [torch.zeros((n, 3), dtype=F).cuda() for n in self.count])
            p = (x0[self.lm_ids] * self.lm_bary[..., None]).sum(1)
            self.stiff = []
            for q in (x0, x1, x2):
                near = torch.cat([1e3 * torch.cdist(q, p[ids]).min(1).values[:, None] / reach for ids, reach in ((LIDS, 7.0), (NOSTRILS[:2] + NOSTRILS[3:12], 5.0), (LIPS, 4.0))], 1).min(1).values
                self.stiff.append(1 - o["loose"] * torch.exp(-0.5 * near ** 2))
        self.d = [torch.zeros((n, 3), dtype=F).cuda() for n in self.count]
        self.tilt = torch.zeros((len(names), 6, 3), dtype=F).cuda()
        self.warp = torch.zeros((len(names), 2, 9, 9), dtype=F).cuda()  # mm; how far each picture bends away from one rigid head

    def surface(self, w, e, d):
        x = self.base + (w @ self.bi).reshape(-1, 3) + (e @ self.be).reshape(-1, 3)
        x0 = x + d[0]
        x1 = torch.sparse.mm(self.step[0], x0) + d[1]
        return x0, x1, torch.sparse.mm(self.step[1], x1) + d[2]

    def eyes(self, w):
        out = []
        for v, b in self.eye.values():
            p = v + torch.tensordot(w, b, 1)
            a = torch.cat([2 * p, torch.ones(len(p), 1).cuda()], 1)
            q = torch.linalg.lstsq(a, (p * p).sum(1, keepdim=True)).solution[:, 0]
            out.append(torch.cat([q[:3], torch.sqrt(q[3:] + (q[:3] ** 2).sum())]))
        ball = torch.stack(out)
        # The eyeball of GNM is 14.5 mm wide, the one of the renderer 11.6 mm (in its own scale): same front, smaller radius.
        r = 1e-3 * self.o["ball_mm"]
        return torch.cat([ball[:, :2], ball[:, 2:3] + ball[:, 3:] - r, torch.full_like(ball[:, 3:], r)], 1)

    def camera(self, i, cams, x):
        r = cameras.FLIP.to(x) @ cameras.rotation(cams[i, :3])
        p = x @ r.T + cams[i, 3:6]
        v = self.views[i]
        f = 3.54 * v.h * torch.exp(cams[i, 6])
        return torch.stack([f * p[:, 0] / p[:, 2] + v.w / 2, f * p[:, 1] / p[:, 2] + v.h / 2], 1), p[:, 2], r

    def bend(self, i, warp, xy):
        """Place in the portrait that belongs to place xy of the rendered head."""
        v = self.views[i]
        g = torch.stack([xy[:, 0] / v.w * 2 - 1, xy[:, 1] / v.h * 2 - 1], 1)[None, None]
        return xy + torch.nn.functional.grid_sample(warp[i:i + 1], g, mode="bicubic", align_corners=True, padding_mode="border")[0, :, 0].T / v.mm

    def picture_loss(self, i, cams, x, x0, normals, tilt, warp=None, report=False, wide=None):
        v, o = self.views[i], self.o
        if not report and not (o["normal"] or o["outline"] or o["outline_back"]):
            nothing = x.new_zeros(())
            return nothing, nothing, nothing, self.landmark_loss(i, cams, x, x0, warp)
        xy, z, r = self.camera(i, cams, x)
        t = self.tris[2]
        hit = raster.rasterize(xy.detach(), z.detach(), t, v.h, v.w)
        where, tri, bary = raster.pixels(hit, xy, z, t)
        n = torch.nn.functional.normalize(raster.interpolate(normals, tri, bary) @ r.T, dim=1) * torch.tensor([1.0, -1.0, -1.0]).cuda()  # x right, y up, z to the viewer
        a, b = where[:, 0], where[:, 1]
        want = v.normal[a, b]
        if not report:
            at = self.bend(i, warp, where.flip(1).to(F) + 0.5)
            g = torch.stack([at[:, 0] / v.w * 2 - 1, at[:, 1] / v.h * 2 - 1], 1)[None, None]
            want = torch.nn.functional.grid_sample(v.wide.permute(2, 0, 1)[None], g, align_corners=False, padding_mode="border")[0, :, 0].T
            want = torch.nn.functional.normalize(want + torch.linalg.cross(v.waves[a, b] @ tilt[i], want), dim=1)
        weight = v.weight[a, b] * (~self.hidden[tri[:, 0]]) * (n[:, 2].detach() > 0.12)
        cos = (n * want).sum(1).clamp(-1, 1)
        if report:
            deg = torch.rad2deg(torch.arccos(cos))[(weight > 0) & (v.skin_weight[a, b] > 0.3)]
            covered = hit >= 0
            # Hair and clothes cover the head, so the IoU counts the area where the portrait shows skin or nothing.
            valid = ((v.kind == 2) & v.inside) | ~v.inside
            valid &= torch.nn.functional.max_pool2d((v.kind == 3).float()[None, None], 9, 1, 4)[0, 0] == 0
            valid[int(v.points[152, 1]) + round(0.35 * float(v.points[152, 1] - v.points[10, 1])):] = False
            both = (covered & v.inside & valid).sum()
            return {"normal_mean_deg": float(deg.mean()), "normal_median_deg": float(deg.median()), "iou": float(both / ((covered | v.inside) & valid).sum().clamp_min(1))}
        # Robust angle: folds the network invents, or that only one picture has, must not win.
        s = 2 - 2 * cos
        normal = (weight * torch.sqrt(s + 0.004)).sum() / v.weight.sum()
        rim = raster.outline_points(xy.detach(), z.detach(), t, self.edges, self.faces, hit)
        if wide is not None:  # the same places with a softened way back
            xy = self.camera(i, cams, wide)[0]
        mid = self.bend(i, warp, xy[self.edges[rim]].mean(1))
        use = v.sample(v.use, mid.detach())
        gap = (v.sample(v.sdf, mid) + v.sample(v.offset, mid.detach())) * v.mm
        haired = v.sample(v.offset, mid.detach()) > 0  # its thickness is a guess: leave it some room
        # The outlines of the pictures disagree by about half a millimetre. Without room for that every outline of a turned head is
        # pressed into the cheek the other pictures see from the front, as a ridge.
        slack = o["slack_mm"][0 if v.gain >= 1 else 1]
        gap = torch.sign(gap) * torch.relu(gap.abs() - torch.where(haired, o["hair_slack_mm"], slack))
        outline = (use * torch.sqrt(gap ** 2 + 0.05)).sum() / use.sum().clamp_min(1)
        q = v.rim[torch.randint(len(v.rim), (min(len(v.rim), 1500),)).cuda()] if len(v.rim) else v.rim
        far, j = torch.cdist(q, mid.detach()).min(1) if len(mid) else (torch.zeros(0).cuda(), torch.zeros(0, dtype=torch.long).cuda())
        near = far * v.mm < 12
        back = torch.sqrt(torch.relu(torch.sqrt((((q[near] - mid[j[near]]) * v.mm) ** 2).sum(1) + 1e-6) - slack) ** 2 + 0.05).mean() if near.any() else outline * 0
        return normal, outline, back, self.landmark_loss(i, cams, x, x0, warp)

    def landmark_loss(self, i, cams, x, x0, warp):
        v = self.views[i]
        p = (x0[self.lm_ids] * self.lm_bary[..., None]).sum(1)
        # Subdivision draws a thin edge back: the lids are compared where the finished surface has them.
        drawn = ((x[self.lm_ids] - x0.detach()[self.lm_ids]) * self.lm_bary[..., None]).sum(1).detach()
        p = p + torch.where(self.lm_edge[:, None], drawn, 0)
        pxy, _, _ = self.camera(i, cams, p)
        err = (self.bend(i, warp, pxy) - v.points) * v.mm
        lw = self.lm_weight * self.lm_vis[i] * self.lm_ok
        lw = lw * self.lm_gain
        return (lw * torch.sqrt((err ** 2).sum(1) + 0.02)).sum() / lw.sum()

    def more(self, x, normals):
        """Further terms of the loss, for classes built on this one (tools/trellis_head/register.py)."""
        return 0

    def report(self):
        with torch.no_grad():
            _, _, x = self.surface(self.w, self.e, self.d)
            n = raster.vertex_normals(x, self.tris[2])
            return {v.name: {k: round(a, 3) for k, a in self.picture_loss(i, self.cams, x, None, n, self.tilt, None, True).items()} for i, v in enumerate(self.views)}

    def run(self, steps, free, log=60):
        o = self.o
        gain = torch.ones(468).cuda()
        gain[LIDS] = o["lids"] / o["landmark"] if free else 1.5
        gain[LIPS] = 2.0
        gain[NOSTRILS] = 2.0
        self.lm_gain = gain
        cams, w, e, tilt, warp = (v.clone().requires_grad_(True) for v in (self.cams, self.w, self.e, self.tilt, self.warp))
        u = [torch.sparse.mm(a, v).requires_grad_(True) for a, v in zip(self.spread, self.d)]
        even = EvenAdam(u, [1e-3 * r for r in o["rate_mm"]])
        rate = [{"params": [cams], "lr": 0.0006 if free else 0.002}, {"params": [w], "lr": 0.006 if free else 0.03}, {"params": [e], "lr": 0.002 if free else 0.01}, {"params": [tilt], "lr": 0.003}, {"params": [warp], "lr": 0.04}]
        opt = torch.optim.Adam(rate, betas=(0.9, 0.95))
        start = time.time()
        first = cams.detach().clone()
        for k in range(steps):
            for g in opt.param_groups:
                g.setdefault("base", g["lr"])
                pace = min(1, (k + 1) / 15) * (0.5 * (1 + np.cos(np.pi * k / steps)) * 0.95 + 0.05)
                g["lr"] = g["base"] * pace
            opt.zero_grad(set_to_none=True)
            d = [Spread.apply(a, b) for a, b in zip(u, self.spread)] if free else self.d
            x0, x1, x = self.surface(w, e, d)
            n = raster.vertex_normals(x, self.tris[2])
            total, parts = 0, []
            wide, wide0 = (WidePull.apply(x, self.pull[0]), WidePull.apply(x0, self.pull[1])) if free else (None, x0)
            for i, v in enumerate(self.views):
                a = self.picture_loss(i, cams, x, wide0, n, tilt, warp, wide=wide)
                parts.append([float(q.detach()) for q in a])
                total = total + v.gain * (o["normal"] * a[0] + o["outline"] * a[1] + o["outline_back"] * a[2] + (o["landmark"] if free else 0.12) * a[3])
            total = total + o["prior"] * (w * w).mean() * 25 + o["expression"] * (e * e).mean() * 25 + o["tilt"] * (tilt ** 2).sum()
            for i, v in enumerate(self.views):  # the trusted picture (weight 1 or more) bends least
                stiff = o["warp"] * (6.0 if v.gain >= 1 else 1.0)
                q = warp[i]
                total = total + stiff * ((q ** 2).mean() + 2 * ((q[:, 1:] - q[:, :-1]) ** 2).mean() + 2 * ((q[..., 1:] - q[..., :-1]) ** 2).mean())
            total = total + 2.0 * ((cams[:, 6] - first[:, 6]) ** 2).sum()
            if free:
                for l in range(3):
                    s = 1e3 * d[l]
                    total = total + o["smooth"][l] * (self.stiff[l] * (torch.sparse.mm(self.lap[l], s) ** 2).sum(1)).mean() + o["size_mm"][l] * (s ** 2).sum(1).mean()
                    m = s[self.mirror[l]] * torch.tensor([-1.0, 1, 1]).cuda()
                    total = total + o["mirror"] * o["size_mm"][l] * ((s - m) ** 2).sum(1).mean()
                if self.holes:  # the front portrait shows how far the nostrils are open
                    v = self.views[0]
                    at = self.bend(0, warp, self.camera(0, cams, x[self.rim])[0])
                    table, edge = self.holes
                    a, b = v.sample(table, at) * v.mm, torch.cdist(edge, at).min(1).values * v.mm
                    total = total + o["nostrils"] * (torch.sqrt(a ** 2 + 0.01).mean() + torch.sqrt(b ** 2 + 0.01).mean())
                total = total + self.more(x, n)
                ball = self.eyes(w)
                for c in ball:  # lids rest on the eyeball
                    gap = (x - c[:3]).norm(dim=1) - c[3]
                    bad = torch.relu(o["eye_gap_mm"] - 1e3 * gap[~self.hidden])
                    total = total + 0.3 * (torch.sqrt(bad ** 2 + 0.01) - 0.1).sum() / 200
                    # The wet edge lies on the ball between the corners; the corners themselves stand off it.
                    q = x[self.margin]
                    side = 1e3 * (q[:, 0] - c[0]).abs().detach()
                    ring = (1e3 * gap[self.margin])[side < 9.5]
                    total = total + o["touch"] * torch.sqrt((ring - 2 * o["eye_gap_mm"]) ** 2 + 0.01).mean()
            total.backward()
            opt.step()
            if free:
                even.step(pace)
            if log and (k % log == 0 or k == steps - 1):
                print(k, "%.4f" % float(total.detach()), np.round(np.array(parts), 3).tolist(), "%.0f s" % (time.time() - start), flush=True)
        with torch.no_grad():
            self.cams, self.w, self.e, self.tilt, self.warp = (a.detach() for a in (cams, w, e, tilt, warp))
            if free:
                self.d = [Spread.solve(b, a.detach()) for a, b in zip(u, self.spread)]


def main(model, map_path, folder, config, start, out, options="{}"):
    o = {**OPTIONS, **json.loads(options)}
    begin = time.time()
    p = Problem(model, map_path, folder, config, start, o)
    reports = {"landmarks_only": p.report()}
    print("landmarks only", json.dumps(reports["landmarks_only"]))
    p.run(o["steps"][0], False)
    reports["model"] = p.report()
    print("model", json.dumps(reports["model"]))
    if o["steps"][1]:
        p.run(o["steps"][1], True)
    reports["free"] = p.report()
    print("free", json.dumps(reports["free"]))
    with torch.no_grad():
        x0, _, x = p.surface(p.w, p.e, p.d)
        zero = [torch.zeros_like(d) for d in p.d]
        plain = p.surface(p.w, p.e, zero)[2]
        fitted = x
        x0, x = (q + torch.tensor(c, dtype=F).cuda() for q, c in ((x0, p.extra[0]), (x, p.extra[2])))  # last: no picture shows these parts
        reports["seconds"] = round(time.time() - begin, 1)
        reports["moved_mm"] = [round(1e3 * float(q), 3) for q in torch.quantile((fitted - plain)[~p.hidden].norm(dim=1), torch.tensor([0.5, 0.9, 0.99]).cuda())]
        reports["tilt_deg"] = [round(float(torch.rad2deg((v.waves[v.weight > 0] @ p.tilt[i]).norm(dim=1).mean())), 2) for i, v in enumerate(p.views)]
        reports["bend_mm"] = []
        for i, v in enumerate(p.views):
            at = v.rim
            reports["bend_mm"].append(round(float(((p.bend(i, p.warp, at) - at) * v.mm).norm(dim=1).mean()), 2))
        e = np.zeros(len(p.head.expression_names))
        e[p.keep] = p.e.cpu().numpy()
        np.savez(out, x=x.cpu().numpy(), x0=x0.cpu().numpy(), plain=plain.cpu().numpy(), d0=p.d[0].cpu().numpy(), d1=p.d[1].cpu().numpy(), d2=p.d[2].cpu().numpy(), identity=p.w.cpu().numpy(),
                 expression=e, cams=p.cams.cpu().numpy(), sizes=p.sizes, names=[v.name for v in p.views], scale=p.scale, eyes=p.eyes(p.w).cpu().numpy(), tris=p.tris[2].cpu().numpy(),
                 tilt=p.tilt.cpu().numpy(), warp=p.warp.cpu().numpy(), report=json.dumps(reports))
    print(json.dumps({k: reports[k] for k in ("seconds", "moved_mm", "tilt_deg", "bend_mm")}))


if __name__ == "__main__":
    main(*sys.argv[1:])
