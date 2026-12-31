"""The head of a Nobody person as plain arrays: surface, texture coordinates and part names, from the pool and the .yhuman file."""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "nobody_port"))
import cage  # noqa: E402
import yrnb  # noqa: E402


class Nobody:
    """Millimetres. `weld` maps a drawn vertex (with its own UV) to a surface vertex."""

    def __init__(self, pool, person=None):
        self.pool = yrnb.read(pool)
        self.person = yrnb.read(person) if person else {}
        q, self.names, self.ids, self.part, sharp = cage.build_cage()
        uq, _ = cage.cut_cage(q, self.ids, self.part)
        assert np.array_equal(q, self.pool["cage_quads"]) and np.array_equal(uq, self.pool["cage_uv_quads"])
        self.levels = cage.levels(len(self.names), q, sharp)
        chart = cage.levels(int(uq.max()) + 1, uq, {})
        x = self.pool["base_cage"].astype(float)
        uv = self.pool["cage_uvs"].astype(float) / 65535
        if person:
            x = x + self.person["control_offset"]
        for a, b in zip(self.levels, chart):
            x, uv = a.carry(x), b.carry(uv)
        if person:
            x = x + self.person["displacement"].view(np.int16) * float(self.person["displacement_scale"][0, 0])
        self.x, self.uv = 1e3 * x, uv
        self.quads, self.uv_quads = self.levels[-1].fine_q, chart[-1].fine_q
        self.weld = np.zeros(len(uv), int)
        self.weld[self.uv_quads.reshape(-1)] = self.quads.reshape(-1)
        diagonal = np.unpackbits(self.pool["quad_diagonals"].reshape(-1), bitorder="little")[:len(self.quads)]
        self.triangles = cage.triangles(self.uv_quads, diagonal)  # drawn vertex numbers
        self.part_of_triangle = np.repeat(np.array(self.part), 128)

    def ring(self, block, name, side):
        """Control vertices of one ring in order, as numbers of the surface."""
        out = []
        for k in range(99):
            for n in (f"{block}/{name}/{k}/{side}", f"{block}/{name}/{k}"):
                if n in self.ids:
                    out.append(self.ids[n])
                    break
            else:
                break
        return np.array(out)

    def curve(self, block, name, side, closed=True):
        """The same ring at the finest level (edge vertices of every step included)."""
        c = self.ring(block, name, side)
        n = len(self.names)
        for level in self.levels:
            key = {(int(a), int(b)): n + i for i, (a, b) in enumerate(zip(level.a, level.b))}
            pairs = list(zip(c, np.roll(c, -1))) if closed else list(zip(c[:-1], c[1:]))
            out = []
            for a, b in pairs:
                out += [a, key[(min(a, b), max(a, b))]]
            c = np.array(out + ([] if closed else [c[-1]]))
            n = level.fine_n
        return c
