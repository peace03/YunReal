"""Unnamed skeleton tree (UniRig, class articulationxl: bone_0..N) -> the humanoid joint names the
Character Conditioner needs. Pure numpy. Input pose: T / A pose, Y up, facing +Z, the character's
left at +X. Extra joints (fingers, hair, extra spine / neck) merge their skin weights into the
mapped ancestor; missing ones (clavicle, ball, spine) are split off their bone.
"""
from __future__ import annotations

import numpy as np

NAMES = ["Root", "pelvis", "spine_01", "spine_02", "spine_03", "neck_01", "head"]
for _s in ("l", "r"):
    NAMES += [f"clavicle_{_s}", f"upperarm_{_s}", f"lowerarm_{_s}", f"hand_{_s}",
              f"thigh_{_s}", f"calf_{_s}", f"foot_{_s}", f"ball_{_s}"]


class RoleError(ValueError):
    pass


def _children(parents):
    out = [[] for _ in parents]
    for i, p in enumerate(parents):
        if p is not None and p >= 0:
            out[p].append(i)
    return out


def _subtree(kids, j):
    out = [j]
    for k in kids[j]:
        out += _subtree(kids, k)
    return out


def _longest_chain(pos, kids, j, score):
    """Chain from j following the child whose subtree scores highest."""
    chain = [j]
    while kids[chain[-1]]:
        chain.append(max(kids[chain[-1]], key=lambda k: max(score(pos[i]) for i in _subtree(kids, k))))
    return chain


def map_humanoid(pos, parents):
    """-> (heads {name: xyz}, tails {name: xyz}, mapped {source joint: name})."""
    pos = np.asarray(pos, float)
    parents = [(-1 if p is None else int(p)) for p in parents]
    kids = _children(parents)
    height = float(np.ptp(pos[:, 1])) or 1.0
    roots = [i for i, p in enumerate(parents) if p < 0]
    if len(roots) != 1:
        raise RoleError("skeleton must have one root")

    def down_child(j, side):  # child subtree that reaches lowest, on one side
        c = [k for k in kids[j] if np.mean(pos[_subtree(kids, k), 0]) * side > 0.02 * height]
        return min(c, key=lambda k: pos[_subtree(kids, k), 1].min()) if c else None

    # Pelvis: the joint with a leg on each side that reaches near the floor.
    floor = pos[:, 1].min()
    pelvis = None
    for j in range(len(pos)):
        l, r = down_child(j, 1), down_child(j, -1)
        if l is not None and r is not None and all(pos[_subtree(kids, k), 1].min() < floor + 0.15 * height for k in (l, r)):
            pelvis = j
            break
    if pelvis is None:
        raise RoleError("no pelvis with two legs found (not a humanoid in T / A pose?)")
    legs = {"l": down_child(pelvis, 1), "r": down_child(pelvis, -1)}

    # Chest: the first joint above the pelvis with an arm on each side.
    def arm_child(j, side):
        c = [k for k in kids[j] if (pos[_subtree(kids, k), 0] * side).max() > 0.2 * height
             and pos[_subtree(kids, k), 1].min() > pos[pelvis, 1]]
        return max(c, key=lambda k: (pos[_subtree(kids, k), 0] * side).max()) if c else None

    queue, chest = [k for k in kids[pelvis] if k not in legs.values()], None
    while queue:
        j = queue.pop(0)
        l, r = arm_child(j, 1), arm_child(j, -1)
        if l is not None and r is not None and l != r:  # one child holding both arms: still below the chest
            chest = j
            break
        queue += kids[j]
    if chest is None:
        raise RoleError("no chest with two arms found")
    arms = {"l": arm_child(chest, 1), "r": arm_child(chest, -1)}

    spine_path = [chest]
    while spine_path[-1] != pelvis:
        spine_path.append(parents[spine_path[-1]])
    spine_path = spine_path[::-1]  # pelvis .. chest
    up = [k for k in kids[chest] if k not in arms.values()]
    head_chain = (_longest_chain(pos, kids, max(up, key=lambda k: pos[_subtree(kids, k), 1].max()), lambda p: p[1])
                  if up else [])
    if not head_chain:
        raise RoleError("no neck / head above the chest")

    heads, tails, mapped = {}, {}, {}
    heads["pelvis"] = pos[pelvis]
    mapped[pelvis] = "pelvis"
    # Spine: three joints resampled along pelvis -> chest; source joints map to the nearest below.
    path = pos[spine_path]
    s = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(path, axis=0), axis=1))])
    spine_names = ["spine_01", "spine_02", "spine_03"]
    for name, f in zip(spine_names, (0.15, 0.5, 0.85)):
        heads[name] = np.array([np.interp(f * s[-1], s, path[:, k]) for k in range(3)])
    for j, at in zip(spine_path[1:], s[1:]):
        mapped[j] = spine_names[min(2, int(3 * at / s[-1] - 0.5))] if s[-1] > 0 else "spine_03"
    mapped[chest] = "spine_03"

    if len(head_chain) >= 2:
        neck, head = head_chain[0], head_chain[1]
        heads["neck_01"], heads["head"] = pos[neck], pos[head]
        mapped[neck], mapped[head] = "neck_01", "head"
        head_end = pos[head_chain[2]] if len(head_chain) > 2 else pos[head] + [0, 0.08 * height, 0]
    else:
        head = head_chain[0]
        heads["neck_01"], heads["head"] = (pos[chest] + pos[head]) / 2, pos[head]
        mapped[head] = "head"
        head_end = pos[head] + [0, 0.08 * height, 0]
    tails["head"] = np.asarray(head_end, float)

    for side, sign in (("l", 1.0), ("r", -1.0)):
        chain = _longest_chain(pos, kids, arms[side], lambda p: sign * p[0])
        if len(chain) < 3:
            raise RoleError(f"arm {side}: only {len(chain)} joints")
        # The wrist is the last joint before fingers branch; without a branch, the last-but-one tip.
        wrist = next((i for i, j in enumerate(chain) if i >= 2 and len(kids[j]) >= 2), None)
        if wrist is None:
            wrist = len(chain) - 1 if len(chain) <= 4 else 3
        if wrist >= 3:
            clav, up_j, low, hand = chain[0], chain[wrist - 2], chain[wrist - 1], chain[wrist]
            heads[f"clavicle_{side}"] = pos[clav]
            mapped[clav] = f"clavicle_{side}"
        else:
            up_j, low, hand = chain[wrist - 2], chain[wrist - 1], chain[wrist]
            heads[f"clavicle_{side}"] = heads["spine_03"] + 0.35 * (pos[up_j] - heads["spine_03"])
        heads[f"upperarm_{side}"], heads[f"lowerarm_{side}"], heads[f"hand_{side}"] = pos[up_j], pos[low], pos[hand]
        mapped[up_j], mapped[low], mapped[hand] = f"upperarm_{side}", f"lowerarm_{side}", f"hand_{side}"
        tips = pos[_subtree(kids, hand)]
        far = tips[np.argmax(np.linalg.norm(tips - pos[hand], axis=1))]
        tails[f"hand_{side}"] = far if np.linalg.norm(far - pos[hand]) > 1e-3 else pos[hand] + (pos[hand] - pos[low]) * 0.4

        chain = _longest_chain(pos, kids, legs[side], lambda p: -p[1])
        if len(chain) < 3:
            raise RoleError(f"leg {side}: only {len(chain)} joints")
        if len(chain) >= 4:  # thigh, calf, foot, ball (a leading hip joint is dropped by taking the last 4)
            thigh, calf, foot, ball = chain[-4:] if pos[chain[-3], 1] > floor + 0.15 * height else (*chain[:3], chain[-1])
            heads[f"ball_{side}"] = pos[ball]
            mapped[ball] = f"ball_{side}"
        else:
            thigh, calf, foot = chain[-3:]
            heads[f"ball_{side}"] = pos[foot] + [0, -0.6 * max(pos[foot, 1] - floor, 0), 0.07 * height]
        heads[f"thigh_{side}"], heads[f"calf_{side}"], heads[f"foot_{side}"] = pos[thigh], pos[calf], pos[foot]
        mapped[thigh], mapped[calf], mapped[foot] = f"thigh_{side}", f"calf_{side}", f"foot_{side}"
        tails[f"ball_{side}"] = heads[f"ball_{side}"] + np.array([0, 0, 0.05 * height])

    heads["Root"] = np.array([heads["pelvis"][0], floor, heads["pelvis"][2]])
    return heads, tails, mapped


PARENT = {"Root": None, "pelvis": "Root", "spine_01": "pelvis", "spine_02": "spine_01", "spine_03": "spine_02",
          "neck_01": "spine_03", "head": "neck_01"}
for _s in ("l", "r"):
    PARENT.update({f"clavicle_{_s}": "spine_03", f"upperarm_{_s}": f"clavicle_{_s}",
                   f"lowerarm_{_s}": f"upperarm_{_s}", f"hand_{_s}": f"lowerarm_{_s}", f"thigh_{_s}": "pelvis",
                   f"calf_{_s}": f"thigh_{_s}", f"foot_{_s}": f"calf_{_s}", f"ball_{_s}": f"foot_{_s}"})
MAIN_CHILD = {"Root": "pelvis", "pelvis": "spine_01", "spine_01": "spine_02", "spine_02": "spine_03",
              "spine_03": "neck_01", "neck_01": "head"}
for _s in ("l", "r"):
    MAIN_CHILD.update({f"clavicle_{_s}": f"upperarm_{_s}", f"upperarm_{_s}": f"lowerarm_{_s}",
                       f"lowerarm_{_s}": f"hand_{_s}", f"thigh_{_s}": f"calf_{_s}", f"calf_{_s}": f"foot_{_s}",
                       f"foot_{_s}": f"ball_{_s}"})


def to_humanoid(pos, parents, skin):
    """skin (V, J) -> (joint list [{name, parent, head, tail}], weights (V, len(NAMES)))."""
    heads, tails, mapped = map_humanoid(pos, parents)
    index = {n: i for i, n in enumerate(NAMES)}
    parents = [(-1 if p is None else int(p)) for p in parents]
    target = []
    for j in range(len(parents)):
        k = j
        while k >= 0 and k not in mapped:
            k = parents[k]
        target.append(index[mapped[k]] if k >= 0 else index["pelvis"])
    skin = np.asarray(skin, float)
    w = np.zeros((len(skin), len(NAMES)))
    for j, t in enumerate(target):
        w[:, t] += skin[:, j]
    empty = w.sum(1) <= 0
    w[empty, index["pelvis"]] = 1.0
    w /= w.sum(1, keepdims=True)
    joints = []
    for n in NAMES:
        tail = tails.get(n, heads.get(MAIN_CHILD.get(n, n)))
        joints.append({"name": n, "parent": -1 if PARENT[n] is None else index[PARENT[n]],
                       "head": [float(x) for x in heads[n]], "tail": [float(x) for x in tail]})
    return joints, w
