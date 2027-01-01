"""Centres and directions of the eyes, read from the front portrait.

usage: python -I gaze.py <refined .npz> <uv .npz> <views .json> <face_landmarker.task> <out .npz> <out refined .npz>
Both belong to one head frame. Carried from another head they show the iris at another height between the lids and leave a gap in
the corners, which changes the look of the eyes more than the lids do: an iris whose upper rim is free reads as a stare.
The person in a front portrait looks into the camera. So the axis of an eye points at the camera, and its centre lies LIMBUS mm
behind the centre of the iris the landmark detector found; the distance from the camera stays as reconstructed.
Output: axis_left, axis_right (unit), centre_left, centre_right, iris_left, iris_right (radius; mm), frame of the renderer, for eye_parts.py; the head with these eyes.
"""
import os
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "nobody_port")]
from brow_strands import Front  # noqa: E402
from view_inputs import detector, landmarks  # noqa: E402

LIMBUS = 9.99  # mm from the centre of the eyeball to the plane of the limbus (sclera 11.6, iris radius 5.9 in eye.slang)
IRIS = (468, 473)  # centres; the four points after each lie on the rim


def main(refined, layout, views, task, out, out_refined):
    d, u = dict(np.load(refined)), np.load(layout)
    front = Front(d, u, views)
    move, turn, k = front.frame
    centre = k * d["eyes"][:, :3].astype(float) @ turn.T + move
    marks, spread = landmarks(detector(task), np.asarray(Image.open(front.image).convert("RGB")))
    camera = (-front.cam[3:6] @ front.turn) * k @ turn.T + move  # head frame, mm
    view = front.turn[2] @ turn.T  # away from the camera
    result = {}
    for n, c in enumerate(centre):
        at = front.picture(c[None])[0]
        i = min(IRIS, key=lambda i: np.linalg.norm(marks[i] - at))
        ray = np.r_[(marks[i] - front.size / 2) / front.f, 1.0] @ front.turn @ turn.T
        axis = (camera - c) / np.linalg.norm(camera - c)
        iris = camera + ray * ((c + LIMBUS * axis - camera) @ view) / (ray @ view)
        new = iris - LIMBUS * axis
        side = "left" if c[0] > 0 else "right"
        result["axis_" + side], result["centre_" + side] = axis, new
        d["eyes"][n, :3] = (new - move) @ turn / k
        rim = np.linalg.norm(marks[i + 1:i + 5] - marks[i], axis=1).mean() / front.px_per_mm
        print("%s: yaw %.1f pitch %.1f deg, centre moved by %s mm, iris radius %.2f mm, spread %.2f px" % (
            side, np.degrees(np.arctan2(axis[0], axis[2])), np.degrees(np.arcsin(axis[1])), (new - c).round(2), rim, spread[i]))
        result["iris_" + side] = rim
    np.savez(out, **result)
    np.savez(out_refined, **d)


if __name__ == "__main__":
    main(*sys.argv[1:])
