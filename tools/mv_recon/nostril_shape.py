"""Nostrils with a smooth rim and a dark canal, on any shape that carries the layout of Nobody.

usage: python -I nostril_shape.py <pool .yhpool> <packed person .yhuman> <refined .npz> <uv .npz> <out refined .npz>
The place of the nostrils is fixed in the texture square (`delikYolu` of skin.slang darkens everything inside the same outline), so no
landmark and no mesh ring is needed. The skin around is read on a polar grid: direction round the opening x distance in shares of its
radius.
1. Along the direction only the slow changes stay (an opening is a bean, not a saw); across the rim the profile stays as it was.
2. Inside the rim the pocket becomes a canal that narrows and goes up and back: its lit back wall is what looked torn.
3. The skin between both nostrils and round the rims is relaxed.
"""
import os
import sys

import numpy as np
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "nobody_port")]
import yrnb  # noqa: E402
from eye_parts import surface  # noqa: E402
from lid_shape import relaxed  # noqa: E402
from pack_gnm import Chart  # noqa: E402
from rings import NOSTRIL  # noqa: E402

# Design values: slow changes that stay (waves round the opening), end of the smoothing in shares of the radius, rim of the canal,
# its depth in mm, its width at the end, its direction (up, into the head).
WAVES, FAR, RIM, DEPTH, END, WAY = 3, 2.6, 0.97, 11.0, 0.45, (0.0, 0.75, -0.66)
COUNT, SHARES = 128, np.linspace(0.5, 3.0, 51)


def polar(uv, sign):
    """Direction and distance (shares of the radius) of texture places from the centre of a nostril."""
    centre, radius = NOSTRIL
    d = np.stack([sign * (400 * uv[:, 0] - 200) - centre[0], 400 * uv[:, 1] - centre[1]], 1)
    a = np.arctan2(d[:, 1], d[:, 0]) % (2 * np.pi)
    return a, np.linalg.norm(d, axis=1) / np.interp(a, np.arange(16) * np.pi / 8, radius, period=2 * np.pi)


def place(a, share, sign):
    centre, radius = NOSTRIL
    r = share * np.interp(a, np.arange(16) * np.pi / 8, radius, period=2 * np.pi)
    return np.stack([200 + sign * (centre[0] + r * np.cos(a)), centre[1] + r * np.sin(a)], -1) / 400


def slow(grid, waves):
    """Low-pass round the opening with equal steps of the real way, so that a dense bunch of vertices counts no more than others."""
    f = np.fft.rfft(grid, axis=0)
    k = np.arange(len(f))
    f *= np.exp(-0.5 * (np.maximum(k - waves, 0) / 1.2) ** 2).reshape(-1, 1, 1)
    return np.fft.irfft(f, len(grid), axis=0)


def at(grid, a, share):
    i = np.concatenate([grid, grid[:1]])
    j = (share - SHARES[0]) / (SHARES[1] - SHARES[0])
    return np.stack([ndimage.map_coordinates(i[..., k], [a / (2 * np.pi) * len(grid), j], order=1, mode="nearest") for k in range(3)], 1)


def main(pool, person, refined, layout, out):
    P, H, d, u = yrnb.read(pool), yrnb.read(person), dict(np.load(refined)), np.load(layout)
    _, uv, tri, weld = surface(P, H, welded=True)
    k, turn = 1e3 * float(u["scale"]), u["turn"]
    start = k * d["x"].astype(float) @ turn.T + u["move"]
    x, soft = start.copy(), np.zeros(len(start))
    chart = Chart(uv, tri)
    for sign in (1, -1):
        angle = np.arange(COUNT) * 2 * np.pi / COUNT
        spots = place(angle[:, None], SHARES[None], sign).reshape(-1, 2)
        t, w, _ = chart(spots)
        grid = (x[weld[tri[t]]] * np.c_[1 - w.sum(1), w][..., None]).sum(1).reshape(COUNT, len(SHARES), 3)
        new = slow(grid, WAVES)
        a, share = polar(uv, sign)
        mine = np.nonzero((share < FAR) & (np.abs(400 * uv[:, 1] - NOSTRIL[0][1]) < 20))[0]
        fade = np.clip((FAR - share[mine]) / (FAR - 1.4), 0, 1)
        fade = fade * fade * (3 - 2 * fade)
        v = weld[mine]
        s = np.maximum(share[mine], RIM)
        moved = x[v] + fade[:, None] * (at(new, a[mine], s) - at(grid, a[mine], s))
        # The canal: the rim drawn together round its middle, which runs up and back.
        rim = at(new, angle, np.full(COUNT, RIM))
        middle = rim.mean(0)
        inner = share[mine] < RIM
        q = 1 - share[mine][inner] / RIM
        here = at(new, a[mine][inner], np.full(inner.sum(), RIM))
        width = 1 - (1 - END) * q
        way = np.array(WAY) / np.linalg.norm(WAY)
        flat = here - middle - ((here - middle) @ way)[:, None] * way * np.minimum(1, 3 * q)[:, None]
        moved[inner] = middle + flat * width[:, None] + way * (DEPTH * q)[:, None]
        rough = np.linalg.norm(grid - new, axis=2)[:, 8:14]
        x[v] = moved
        soft[v] = np.maximum(soft[v], 0.5 * np.clip((share[mine] - 1.0) / 0.3, 0, 1) * fade)
        print("%s nostril: %d vertices, rim moved %.2f mm (largest %.2f), opening %.1f x %.1f mm" % (
            "left" if sign > 0 else "right", len(mine), rough.mean(), rough.max(), *np.sort(np.ptp(rim, axis=0))[1:]))
    # Between the nostrils.
    p = 400 * uv
    bridge = np.clip((16 - np.abs(p[:, 0] - 200)) / 6, 0, 1) * np.clip((13 - np.abs(p[:, 1] - NOSTRIL[0][1])) / 5, 0, 1)
    outside = np.minimum(polar(uv, 1)[1], polar(uv, -1)[1]) > 1.15
    soft[weld] = np.maximum(soft[weld], bridge * outside)
    x = relaxed(x, weld[tri], soft, 40)
    d["x"] = (d["x"] + (x - start) @ turn / k).astype(np.float32)
    np.savez(out, **d)


if __name__ == "__main__":
    main(*sys.argv[1:])
