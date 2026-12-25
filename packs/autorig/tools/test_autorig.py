"""Self-check without GPU or weights: python packs/autorig/tools/test_autorig.py"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import autorig  # noqa: E402
import role_map  # noqa: E402


def humanoid():
    pos, parents = [], []

    def chain(parent, *points):
        for p in points:
            pos.append(p)
            parents.append(parent)
            parent = len(pos) - 1
        return parent

    hips = chain(-1, (0, 0.94, 0))
    chest = chain(hips, (0, 1.02, 0), (0, 1.09, 0), (0, 1.19, 0))  # two spine joints hold both arms
    chain(chest, (0, 1.51, 0), (0, 1.62, 0))
    for s in (1, -1):
        hand = chain(chest, (0.03 * s, 1.44, 0), (0.18 * s, 1.44, 0), (0.36 * s, 1.26, 0), (0.49 * s, 1.16, 0.17))
        for finger in (0.24, 0.21):
            chain(hand, (0.54 * s, 1.12, finger), (0.55 * s, 1.09, finger))
        chain(hips, (0.11 * s, 0.93, 0), (0.17 * s, 0.49, 0), (0.24 * s, 0.08, 0), (0.24 * s, 0.02, 0.11))
    return np.array(pos, float), parents


pos, parents = humanoid()
skin = np.random.default_rng(0).random((200, len(pos)))
joints, w = role_map.to_humanoid(pos, parents, skin)
by = {j["name"]: j for j in joints}
assert [j["name"] for j in joints] == role_map.NAMES
assert np.allclose(by["upperarm_l"]["head"], (0.18, 1.44, 0)) and np.allclose(by["hand_r"]["head"], (-0.49, 1.16, 0.17))
assert np.allclose(by["foot_l"]["head"], (0.24, 0.08, 0)) and np.allclose(w.sum(1), 1)
assert all(j["parent"] < i for i, j in enumerate(joints))
try:
    role_map.map_humanoid([(0, 0, 0), (0, 1, 0)], [-1, 0])
    raise AssertionError("a two-bone chain is not a humanoid")
except role_map.RoleError:
    pass

# Voxelizer: a unit cube is filled, nothing outside it.
c = np.array([[x, y, z] for x in (-.5, .5) for y in (-.5, .5) for z in (-.5, .5)], float)
f = np.array([[0, 1, 3], [0, 3, 2], [4, 6, 7], [4, 7, 5], [0, 4, 5], [0, 5, 1], [2, 3, 7], [2, 7, 6], [0, 2, 6],
              [0, 6, 4], [1, 5, 7], [1, 7, 3]])
v = autorig.voxelize(c, f, grid=32)
assert np.abs(v).max() <= 0.5 + 2 / 32 and 0.9 < len(v) / 16 ** 3 < 1.45
print("pack:autorig self-check OK")
