# Writes scene/variation.yun.scene.json: a plank wall, window panes and posts, each group one mesh and
# one material, so every group is a single GPU-instanced draw. Run: python -P make_scene.py
import json, os

HERE = os.path.dirname(os.path.abspath(__file__))
SCENE = os.path.join(HERE, "scene")


def material(name, color, rough):
    doc = {"version": "1.0", "shader": "pbr_deferred",
           "scalars": {"metallic": 0.0, "roughness": rough}, "vectors": {"base_color": color}}
    with open(os.path.join(SCENE, "materials", name + ".yun.mat.json"), "w", newline="\n") as f:
        f.write(json.dumps(doc, indent=1) + "\n")


def box(eid, pos, scale, mat):
    return {"id": eid, "name": eid, "components": {
        "Transform": {"position": pos, "rotation_euler_deg": [0, 0, 0], "scale": scale},
        "MeshRenderer": {"mesh": "procedural://cube", "material": f"materials/{mat}.yun.mat.json"}}}


material("plank", [0.34, 0.19, 0.09, 1.0], 0.65)
material("window", [0.05, 0.09, 0.14, 1.0], 0.25)
material("post", [0.55, 0.53, 0.48, 1.0], 0.75)
material("ground", [0.18, 0.18, 0.18, 1.0], 0.9)

entities = [
    {"id": "cam", "name": "cam", "components": {
        "Transform": {"position": [0, 2.2, 8.5], "rotation_euler_deg": [0, 0, 0], "scale": [1, 1, 1]},
        "Camera": {"fov_deg": 55, "near_plane": 0.1, "far_plane": 500, "primary": True}}},
    {"id": "sun", "name": "sun", "components": {
        "Transform": {"position": [0, 10, 0], "rotation_euler_deg": [-45, 30, 0], "scale": [1, 1, 1]},
        "DirectionalLight": {}}},
    box("ground", [0, -0.1, 0], [40, 0.2, 40], "ground"),
]
entities += [box(f"plank_{i}", [-6.15 + i * 0.3, 1.9, -1.0], [0.28, 3.8, 0.1], "plank") for i in range(42)]
entities += [box(f"window_{r}_{c}", [-4.9 + c * 1.4, 1.1 + r * 1.3, -0.9], [0.8, 0.9, 0.06], "window")
             for r in range(3) for c in range(8)]
entities += [box(f"post_{i}", [-5.4 + i * 1.2, 0.5, 1.5], [0.18, 1.0, 0.18], "post") for i in range(10)]
with open(os.path.join(SCENE, "variation.yun.scene.json"), "w", newline="\n") as f:
    f.write(json.dumps({"version": "1.0", "entities": entities}, indent=1) + "\n")
