"""Cameras of the fitted portraits as views for `yunreal_cli portrait-review`: the camera stands still and the head turns, as in the pictures.
usage: python make_views.py <fit .npz> <views.json out> [crops.json out]
Every view comes twice: in the studio light of the renderer and, as <name>_soft, with a broad key beside the camera like the light of the portraits.
The middle 1080 x 1080 pixels of a 1920 x 1080 frame show what the square portrait shows. Close-ups turn the camera to one place
of the front picture; crops.json tells which square of the portrait (0..1) each view covers."""
import json
import sys

import numpy as np

EYE = np.array([0.0, -0.018, 1.53])
FLIP = np.diag([1.0, -1.0, -1.0])  # picture axes (x right, y down, z ahead) to the axes of the renderer
CLOSE = {"eye_1to1": ([33.0, 17.5, 80], 46), "skin_1to1": ([38.0, -22, 70], 46), "lips_1to1": ([0, -45, 95], 64), "hair_1to1": ([22.0, 92, 70], 70),
         "ear_1to1": ([70.0, -2, 0], 90),
         "nose_1to1": ([0, -14, 100], 52), "nose45_1to1": ([0, -14, 100], 52), "noseside_1to1": ([0, -14, 100], 52), "eye45_1to1": ([33.0, 17.5, 80], 46)}  # place on the head in mm, height of the picture in mm
FROM = {"ear_1to1": "side", "nose45_1to1": "deg45", "noseside_1to1": "side", "eye45_1to1": "deg45"}
SOFT = dict(key_yaw=-14.0, key_pitch=24.0, key_level=0.42, fill_level=2.4, rim_level=2.0)


def main():
    cams = {k: v if isinstance(v, dict) else json.loads(v) for k, v in json.loads(str(np.load(sys.argv[1])["cams"])).items()}
    views, crops = [], {}

    def add(name, cam, look=None, height=None):
        R, t, f, c, size = np.array(cam["R"]), np.array(cam["t"]) / 1000, cam["f"], np.array(cam["c"]), cam["size"]
        pose = np.eye(4)
        pose[:3, :3], pose[:3, 3] = FLIP @ R, FLIP @ t + EYE
        ahead, half = np.array([0, 0, -1.0]), size[1] / 2 / f
        focus = float(-(pose[:3, :3] @ [0, 0.01, 0.075] + pose[:3, 3] - EYE)[2])
        crop = [0, 0, 1, 1]
        if look is not None:
            d = pose[:3, :3] @ np.array(look, float) / 1000 + pose[:3, 3] - EYE
            focus = float(np.linalg.norm(d))
            ahead = d / focus
            half = height / 2000 / focus
            at = np.array([d[0], -d[1]]) / -d[2] * f + c
            r = half * f / -ahead[2]
            crop = [*((at - r) / size[0]).tolist(), *((at + r) / size[0]).tolist()]
        crops[name] = crop
        views.append(dict(name=name, eye=EYE.tolist(), forward=ahead.tolist(), tan_half_fov=half, focus_distance=focus, aperture=0.0085 if look is None else 0.002,
                          exposure=1.85, backdrop=1.0, head_pose=pose.T.ravel().tolist()))

    for name in ("front", "deg45", "side"):
        add(name, cams[name])
    for name, (look, height) in CLOSE.items():
        add(name, cams[FROM.get(name, "front")], look, height)
    views += [v | SOFT | {"name": v["name"] + "_soft"} for v in views]
    with open(sys.argv[2], "w", encoding="utf-8") as f:
        json.dump(views, f, indent=1)
    if len(sys.argv) > 3:
        with open(sys.argv[3], "w", encoding="utf-8") as f:
            json.dump({k + s: [FROM.get(k, "front") if k in CLOSE else k, v] for s in ("", "_soft") for k, v in crops.items()}, f, indent=1)


if __name__ == "__main__":
    main()
