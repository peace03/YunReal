"""Numbers of a person that the renderer needs besides tables: neckline of the shirt in the portraits, as heights v of the texture
square over 32 steps of u (0..1), and height of the upper lid fold over the lid edge.
usage: python collar.py <shape folder> <views.json> <fit .npz> <person.json> <out .json> [picture]
The result also carries KEPT of person.json and is what pack_data.py --new-person reads."""
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage

from head_mesh import Camera, Shape, clay, tri_normals, unit
from person_hair import look

STEPS = 32
FOLD_X = np.arange(-14, 15, 4)  # mm outwards from the middle of the eye
KEPT = ("ear_glow", "lid_line", "nostril", "lid_tone", "eye")


def lid_fold(shape, X, eyes):
    """Way over the skin from the lid edge (ring F) to the fold (ring C) at FOLD_X, right eye first."""
    out = []
    for side, eye, sign in (("R", eyes[1], -1), ("L", eyes[0], 1)):
        F, P, C = ([shape.names.index(f"goz/{ring}/{i}/{side}") for i in range(1, 10)] for ring in "FPC")
        way = np.linalg.norm(X[F] - X[P], axis=1) + np.linalg.norm(X[P] - X[C], axis=1)
        x = sign * (X[C][:, 0] - eye[0])
        curve = np.polyfit(x, way, 3)  # a fold is smooth, nine measured corners are not
        out.append(np.polyval(curve, np.clip(FOLD_X, x.min(), x.max())).round(2).tolist())
    return out


def main():
    shape, d = Shape(sys.argv[1]), np.load(sys.argv[3])
    spec = json.loads(Path(sys.argv[2]).read_text(encoding="utf-8"))
    X, cams = d["X"], {k: Camera.from_json(v) for k, v in json.loads(str(d["cams"])).items()}
    normal, uv = unit(tri_normals(X, shape.tris)), shape.uv[shape.first]
    folder = Path(sys.argv[2]).parent
    votes, seen = np.zeros(len(X)), np.zeros(len(X))
    for v in spec["views"]:
        lum, _, cam, _ = look(shape, X, normal, v, folder, cams[v["name"]])
        low = np.isfinite(lum) & (X[:, 1] < -75)
        skin = np.nanmedian(lum[(X[:, 1] > -60) & (X[:, 2] > 40)])
        w = low * np.clip((normal * unit(cam.eye - X)).sum(1), 0, 1) ** 2 * v["weight"]
        votes += np.where(low, np.nan_to_num(lum) < 0.12 * skin, 0) * w
        seen += w
    dark = np.where(seen > 0.02, votes / np.maximum(seen, 1e-9), np.nan)
    line = np.full(STEPS, np.nan)
    for i in range(STEPS):
        m = np.isfinite(dark) & (np.abs(uv[:, 0] - (i + 0.5) / STEPS) < 0.6 / STEPS)
        a, b = uv[m & (dark > 0.5), 1], uv[m & (dark <= 0.5), 1]
        if len(a) < 4 or len(b) < 4:
            continue
        cuts = np.linspace(uv[m, 1].min(), uv[m, 1].max(), 80)
        line[i] = cuts[np.argmin([(a > c).sum() + (b < c).sum() for c in cuts])]
    found = np.isfinite(line)
    line = np.where(found, line, line[::-1])  # a side no picture shows takes the other one
    known = np.nonzero(np.isfinite(line))[0]
    line = np.interp(np.arange(STEPS), known, line[known])
    line = ndimage.gaussian_filter1d(0.5 * (line + line[::-1]), 0.7, mode="nearest")
    print("collar: %d of %d columns seen, v %.3f..%.3f, middle %.3f" % (found.sum(), STEPS, line.min(), line.max(), line[STEPS // 2]))
    person = json.loads(Path(sys.argv[4]).read_text(encoding="utf-8"))
    fold = lid_fold(shape, X, d["eyes"])
    print("lid fold", fold)
    look_ = {"neckline": line.round(4).tolist(), "lid_fold": fold, **{k: person[k] for k in KEPT}}
    Path(sys.argv[5]).write_text(json.dumps(look_), encoding="utf-8")
    if len(sys.argv) > 6:
        shirt = uv[:, 1] < np.interp(uv[:, 0] * STEPS - 0.5, np.arange(STEPS), line)
        rows = []
        for v in spec["views"]:
            c = cams[v["name"]]
            photo = np.asarray(Image.open(folder / v["image"]).convert("RGB").resize(c.size)) / 255.0
            drawn = clay(X, shape.tris, c, values=np.where((shirt & (X[:, 1] < -60))[:, None], [1.0, 0.2, 0.2], [0.8, 0.8, 0.8]))
            rows.append(np.where(drawn.sum(2, keepdims=True) > 0, 0.5 * photo + 0.5 * drawn, photo))
        Image.fromarray((np.concatenate(rows, 1) * 255).astype("u1")).resize((1536, 512)).save(sys.argv[6])


if __name__ == "__main__":
    main()
