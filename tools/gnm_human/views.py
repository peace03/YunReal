"""Review views of the virtual persons for `yunreal_cli portrait-review`.

usage: python -P views.py <out .json>
The head frame has +y up and +z out of the face; eyes near (+-0.031, 0.019, 0.10), mouth near (0, -0.048, 0.10)."""
import json
import math
import sys

# Studio balance of the earlier experiments (design values).
STUDIO = dict(key_yaw=45.0, key_pitch=30.0, key_level=0.9, fill_yaw=-48.0, fill_pitch=20.0, fill_level=2.2, rim_level=1.5,
              backdrop=2.0, exposure=1.1)


def view(name, target, distance, half_height, turn=0.0, mouth=0.0, aperture=0.003):
    eye = [target[0], target[1], target[2] + distance]
    c, s = math.cos(math.radians(turn)), math.sin(math.radians(turn))
    pose = [c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1]  # column-major, yaw about the neck axis
    return STUDIO | dict(name=name, eye=eye, forward=[0.0, 0.0, -1.0], tan_half_fov=half_height / distance, focus_distance=distance,
                         aperture=aperture, mouth_open=mouth, head_pose=pose)


VIEWS = [
    view("front", (0.0, -0.03, 0.08), 1.45, 0.19),
    view("deg45", (0.0, -0.03, 0.06), 1.45, 0.19, turn=45.0),
    view("mouth_open", (0.0, -0.06, 0.09), 0.6, 0.06, mouth=1.0),
    view("eye_1to1", (0.031, 0.019, 0.10), 0.55, 0.018),
    view("skin_1to1", (0.042, -0.018, 0.095), 0.55, 0.018),
    view("full_body", (0.0, -0.70, 0.0), 5.0, 0.98, aperture=0.0),
]

if __name__ == "__main__":
    with open(sys.argv[1], "w", encoding="utf-8", newline="\n") as f:
        json.dump(VIEWS, f, indent=1)
