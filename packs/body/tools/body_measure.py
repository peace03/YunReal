"""Body measurements of an MHR body, in the terms of schemas/yun.body_measurements.schema.json (Phase J-2)."""
from __future__ import annotations

import numpy as np

from mhr_rig import MhrRig

KEYS = ("height", "shoulder_width", "chest", "waist", "hip", "arm_length", "inseam", "neck")


def hull_perimeter(points) -> float:
    """Perimeter of the 2D convex hull: a tape measure bridges the hollows."""
    p = np.unique(np.round(points, 9), axis=0)
    if len(p) < 3:
        return 0.0
    rows = p.tolist()

    def chain(seq):
        out = []
        for q in seq:
            while len(out) > 1 and (out[-1][0] - out[-2][0]) * (q[1] - out[-2][1]) <= (out[-1][1] - out[-2][1]) * (q[0] - out[-2][0]):
                out.pop()
            out.append(q)
        return out[:-1]

    h = np.array(chain(rows) + chain(rows[::-1]))
    return float(np.linalg.norm(h - np.roll(h, 1, 0), axis=1).sum())


class Tape:
    """Fixed vertex sets of one rig (found once on the base shape), then measurements of any body of it."""

    def __init__(self, rig: MhrRig):
        self.rig = rig
        self.j = {n: i for i, n in enumerate(rig.joint_names)}
        arm = self._weight(lambda n: any(k in n for k in ("clavicle", "uparm", "lowarm", "wrist", "thumb", "index", "middle", "ring", "pinky")))
        head = self._weight(lambda n: n in ("c_head", "c_jaw") or any(k in n for k in ("teeth", "tongue", "eye")))
        self.torso_edges = self._edges((arm < 0.5) & (head < 0.5))
        self.neck_edges = self._edges(arm < 0.5)
        base = rig.base_shape
        leg = self._weight(lambda n: any(k in n for k in ("upleg", "root", "spine0")))
        self.crotch = np.flatnonzero((np.abs(base[:, 0]) < 0.15) & (leg > 0.5) & (base[:, 1] < rig.skeleton({})[0][self.j["root"], 1]))
        # Armpit: the lowest vertex on the border of the arm-weighted and the torso-weighted skin.
        f = rig.faces
        is_arm = arm >= 0.5
        border = f[is_arm[f].any(1) & ~is_arm[f].all(1)]
        self.armpit = np.unique(border)
        if not len(self.crotch) or not len(self.armpit):
            raise ValueError("measurement landmarks not found")

    def _weight(self, pred):
        mask = np.array([pred(n) for n in self.rig.joint_names])
        return (self.rig.skin_weights * mask[self.rig.skin_indices]).sum(1)

    def _edges(self, keep):
        f = self.rig.faces[keep[self.rig.faces].all(1)]
        return np.unique(np.sort(np.concatenate([f[:, :2], f[:, 1:], f[:, ::2]]), axis=1), axis=0)

    @staticmethod
    def _girth(v, edges, origin, normal, u, w):
        d = (v - origin) @ normal
        a, b = d[edges[:, 0]], d[edges[:, 1]]
        cut = (a > 0) != (b > 0)
        if cut.sum() < 3:
            return 0.0
        e, t = edges[cut], (a[cut] / (a[cut] - b[cut]))[:, None]
        p = v[e[:, 0]] * (1 - t) + v[e[:, 1]] * t
        return hull_perimeter(np.stack([p @ u, p @ w], 1))

    def torso_girth(self, v, y):
        x, up, z = np.eye(3)
        return self._girth(v, self.torso_edges, up * y, up, x, z)

    def measure(self, v, joints, slices: int = 14) -> dict:
        """Metres; `v`, `joints` in cm as MhrRig.body returns them."""
        pos = lambda n: joints[self.j[n]]
        sole, top = v[:, 1].min(), v[:, 1].max()
        crotch = v[self.crotch, 1].min()
        armpit = v[self.armpit, 1].min()
        girth = lambda lo, hi: np.array([self.torso_girth(v, y) for y in np.linspace(lo, hi, slices)])
        ys = np.linspace(pos("root")[1], armpit, slices)
        g = np.array([self.torso_girth(v, y) for y in ys])
        k = int(np.argmin(g[1:-1])) + 1
        chest = girth(ys[k], armpit - 0.5).max()
        hip = girth(crotch + 0.5, ys[k]).max()
        lo, hi = pos("c_neck"), pos("c_head")
        n = (hi - lo) / np.linalg.norm(hi - lo)
        x = np.array([1.0, 0.0, 0.0])
        neck = min(self._girth(v, self.neck_edges, lo + (hi - lo) * t, n, x, np.cross(n, x)) for t in np.linspace(0.25, 0.85, 7))
        dist = lambda a, b: np.linalg.norm(pos(a) - pos(b))
        cm = {"height": top - sole, "shoulder_width": dist("l_uparm", "r_uparm"), "chest": chest, "waist": g[k], "hip": hip,
              "arm_length": dist("l_uparm", "l_lowarm") + dist("l_lowarm", "l_wrist"), "inseam": crotch - sole, "neck": neck}
        return {key: float(cm[key]) / 100.0 for key in KEYS}
