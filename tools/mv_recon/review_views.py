"""Views for `yunreal_cli portrait-review` from the cameras of the reconstruction, and the squares of the portraits they cover.

usage: python -I review_views.py <refined .npz> <uv .npz> <review_views.json of the older fit> <views out .json> <crops out .json>
Close-ups cover the same squares of the portraits as the older views, so both sheets show the same places. The head keeps the
place the lights of the studio expect; the camera steps back instead (the older fit assumed a wider lens).
"""
import json
import sys

import numpy as np

FLIP = np.diag([1.0, -1.0, -1.0])  # picture axes (x right, y down, z ahead) to the axes of the renderer
# Balance of the studio views (the _soft views keep their own light). Design values: the key and the fill stand 45 degrees to either
# side, where the cells of the cheeks beside the nose mirror them. The older balance was key -44/43, fill 87/15, all levels 1,
# backdrop 1 and exposure 1.85.
STUDIO = dict(key_yaw=45.0, key_pitch=30.0, key_level=0.9, fill_yaw=-48.0, fill_pitch=20.0, fill_level=2.2, rim_level=1.5,
              backdrop=2.0, exposure=1.1)


def rotation(w):
    a = np.linalg.norm(w)
    if a == 0:
        return np.eye(3)
    k = w / a
    x = np.array([[0, -k[2], k[1]], [k[2], 0, -k[0]], [-k[1], k[0], 0]])
    return np.eye(3) + np.sin(a) * x + (1 - np.cos(a)) * x @ x


def main(refined, layout, older, views_out, crops_out):
    d, u = np.load(refined), np.load(layout)
    size, turn, move = float(u["scale"]), u["turn"], u["move"] / 1e3
    old = json.load(open(older, encoding="utf-8"))
    names = [str(n) for n in d["names"]]
    full = {tuple(np.round(v["head_pose"], 6)): v["name"] for v in old if v["name"] in names}
    views, crops = [], {}
    for v in old:
        source = full[tuple(np.round(v["head_pose"], 6))]
        cam = d["cams"][names.index(source)].astype(float)
        f = 3.54 * np.exp(cam[6])
        wide = 0.5 / next(o for o in old if o["name"] == source)["tan_half_fov"]
        ahead = np.array(v["forward"])
        at = np.array([ahead[0], -ahead[1]]) / -ahead[2] * wide + 0.5
        r = v["tan_half_fov"] * wide / -ahead[2]
        crops[v["name"]] = [source, [*(at - r).tolist(), *(at + r).tolist()]]
        # Turned to the renderer: p = size * turn * x + move, picture = FLIP * rotation * x + t, everything scaled by size.
        pose = np.eye(4)
        pose[:3, :3] = FLIP @ FLIP @ rotation(cam[:3]) @ turn.T
        place = size * (FLIP @ cam[3:6]) - pose[:3, :3] @ move
        eye = np.array([0.0, -0.018, np.array(next(o for o in old if o["name"] == source)["head_pose"]).reshape(4, 4)[3, 2] - place[2]])
        pose[:3, 3] = place + eye
        a = np.array([(at[0] - 0.5) / f, -(at[1] - 0.5) / f, -1.0])
        a /= np.linalg.norm(a)
        close = r < 0.4
        face = pose[:3, :3] @ [0, 0.01, 0.075] + pose[:3, 3] - eye
        focus = float(-face[2])
        if close:  # nearest skin along the middle ray
            x = (size * d["x"][::3] @ turn.T + move) @ pose[:3, :3].T + pose[:3, 3] - eye
            along = x @ a
            near = np.linalg.norm(x - along[:, None] * a, axis=1) < 0.004
            focus = float(along[near].min()) if near.any() else focus
        light = {} if v["name"].endswith("_soft") else STUDIO
        views.append(v | light | dict(eye=eye.tolist(), forward=a.tolist(), tan_half_fov=float(r / f * -a[2]), focus_distance=focus, head_pose=pose.T.ravel().tolist()))
    with open(views_out, "w", encoding="utf-8", newline="\n") as file:
        json.dump(views, file, indent=1)
    with open(crops_out, "w", encoding="utf-8", newline="\n") as file:
        json.dump(crops, file, indent=1)


if __name__ == "__main__":
    main(*sys.argv[1:])
