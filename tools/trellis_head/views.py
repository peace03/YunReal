"""Views for `yunreal_cli portrait-review` and the squares they cover, from the cameras of the registration.

usage: python -I views.py <refined .npz> <uv .npz> <views folder> <side picture> <views out .json> <squares out .json> [--profile-90]
Front and side have the camera of their picture. 45 degrees has no picture: the front camera goes around the middle of the head.
Close-ups are squares of fixed size in mm around a landmark of the front picture.
"""
import json
import os
import sys

import numpy as np
from scipy.spatial.transform import Rotation

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "mv_recon"))
from review_views import FLIP, STUDIO, rotation  # noqa: E402

SOFT = dict(key_yaw=-14.0, key_pitch=24.0, key_level=0.42, fill_level=2.4, rim_level=2.0, backdrop=1.0, exposure=1.85)
# name: landmark of the middle, offset and half width in mm
CLOSE = {"eye_1to1": ((33, 133), (0, 0), 23), "nose_1to1": ((4,), (0, -6), 26), "skin_1to1": ((50,), (4, 0), 23), "hair_1to1": ((127,), (-22, 20), 40)}


def around(cam, degrees, centre):
    """The camera after the head turned by `degrees` about the vertical line through `centre`."""
    r, y = rotation(cam[:3]), Rotation.from_euler("y", degrees, degrees=True).as_matrix()
    return np.r_[Rotation.from_matrix(r @ y).as_rotvec(), cam[3:6] + FLIP @ r @ (centre - y @ centre), cam[6]]


def main(refined, layout, folder, side, views_out, squares_out, mode=""):
    if mode not in ("", "--profile-90"):
        raise ValueError(f"unknown profile mode: {mode}")
    d, u = np.load(refined), np.load(layout)
    size, turn, move = float(u["scale"]), u["turn"], u["move"] / 1e3
    names = [str(n) for n in d["names"]]
    cams = {n: c.astype(float) for n, c in zip(names, d["cams"])}
    x = d["x"].astype(float)
    centre = d["eyes"][:, :3].mean(0) - [0, 0.02, 0.06]
    front = cams["front"]
    marks = np.load(f"{folder}/front.npz")["landmarks"][:, :2]
    high, wide = np.load(f"{folder}/front.npz")["kind"].shape
    f = 3.54 * np.exp(front[6])
    profile = cams[side]
    if mode == "--profile-90":
        relative = rotation(front[:3]).T @ rotation(profile[:3])
        yaw = np.degrees(np.arctan2(relative[0, 2], relative[2, 2]))
        if abs(yaw) < 1:
            raise ValueError("the registered profile does not determine which side to render")
        print(f"{side}: registered yaw {yaw:.2f} degrees; comparison orbit {np.copysign(90, yaw):.0f} degrees")
        profile = around(front, np.copysign(90, yaw), centre)
    shots = {"front": (front, (0.5, 0.5), 0.5, "front"), "deg45": (around(front, -45, centre), (0.5, 0.5), 0.5, ""), "side": (profile, (0.5, 0.5), 0.5, side)}
    far = (FLIP @ rotation(front[:3]) @ (d["eyes"][:, :3].mean(0) + [0, 0, 0.012]) + front[3:6])[2]
    for name, (at, off, half) in CLOSE.items():
        mm = f / far * 1e-3
        p = (marks[list(at)].mean(0) - [wide / 2, high / 2]) / high + 0.5 + np.array([off[0], -off[1]]) * mm
        shots[name] = (front, tuple(p), half * mm, "front")
    views, squares = [], {}
    for name, (cam, at, r, source) in shots.items():
        f = 3.54 * np.exp(cam[6])
        squares[name] = dict(picture=source, cam=cam.tolist(), box=[at[0] - r, at[1] - r, at[0] + r, at[1] + r])
        pose = np.eye(4)
        pose[:3, :3] = rotation(cam[:3]) @ turn.T  # p = size * turn * x + move, picture = FLIP * rotation * x + t
        place = size * (FLIP @ cam[3:6]) - pose[:3, :3] @ move
        eye = np.array([0.0, -0.018, 0.01 - place[2]])
        pose[:3, 3] = place + eye
        a = np.array([(at[0] - 0.5) / f, -(at[1] - 0.5) / f, -1.0])
        a /= np.linalg.norm(a)
        focus = -float((pose[:3, :3] @ [0, 0.01, 0.075] + pose[:3, 3] - eye)[2])
        if r < 0.4:  # nearest skin along the middle ray
            q = (size * x[::3] @ turn.T + move) @ pose[:3, :3].T + pose[:3, 3] - eye
            along = q @ a
            near = np.linalg.norm(q - along[:, None] * a, axis=1) < 0.004
            focus = float(along[near].min()) if near.any() else focus
        for end, light in (("", STUDIO), ("_soft", SOFT)):
            views.append(dict(name=name + end, eye=eye.tolist(), forward=a.tolist(), tan_half_fov=float(r / f * -a[2]), focus_distance=focus,
                              aperture=0.009 if r == 0.5 else 0.002, head_pose=pose.T.ravel().tolist(), **light))
    for path, data in ((views_out, views), (squares_out, squares)):
        with open(path, "w", encoding="utf-8", newline="\n") as file:
            json.dump(data, file, indent=1)


if __name__ == "__main__":
    main(*sys.argv[1:])
