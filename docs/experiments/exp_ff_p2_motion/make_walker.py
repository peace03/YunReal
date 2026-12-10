"""P2 스킨 샘플 생성기: 19관절 보행 캐릭터(캡슐 메시 + LBS 가중치)와 walk/idle 클립을 glTF로 쓴다.

결정적 출력(난수 없음). 사용: python make_walker.py <out.gltf>
- 좌표: Y 위, 캐릭터 정면 +Z, 왼쪽 +X, 단위 m.
- walk: 주기 1.0 s, 보폭 0.5 m(속도 1.0 m/s), 루트 모션 포함. 디딤발은 2-본 IK로 지면에 고정되고
  스윙은 smootherstep 수평 + 사인 높이 궤적이다. 30 fps 키, 2 s(61키).
- idle: 2 s, 발 고정, 골반 미세 흔들림과 호흡.
"""
import base64
import json
import math
import struct
import sys

# ---------------------------------------------------------------- quaternion / vector helpers
def v_add(a, b): return [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
def v_sub(a, b): return [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
def v_mul(a, s): return [a[0] * s, a[1] * s, a[2] * s]
def v_dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def v_cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
def v_len(a): return math.sqrt(v_dot(a, a))
def v_norm(a):
    l = v_len(a)
    return [a[0] / l, a[1] / l, a[2] / l]

# quaternion as [x, y, z, w]
def q_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return [aw * bx + ax * bw + ay * bz - az * by,
            aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw,
            aw * bw - ax * bx - ay * by - az * bz]
def q_conj(q): return [-q[0], -q[1], -q[2], q[3]]
def q_axis_angle(axis, ang):
    s = math.sin(ang * 0.5)
    n = v_norm(axis)
    return [n[0] * s, n[1] * s, n[2] * s, math.cos(ang * 0.5)]
def q_rotate(q, v):
    p = q_mul(q_mul(q, [v[0], v[1], v[2], 0.0]), q_conj(q))
    return p[:3]
def q_from_to(a, b):
    a = v_norm(a); b = v_norm(b)
    d = v_dot(a, b)
    if d > 0.999999:
        return [0.0, 0.0, 0.0, 1.0]
    c = v_cross(a, b)
    q = [c[0], c[1], c[2], 1.0 + d]
    l = math.sqrt(sum(x * x for x in q))
    return [x / l for x in q]
def q_norm(q):
    l = math.sqrt(sum(x * x for x in q))
    return [x / l for x in q]

IDENT = [0.0, 0.0, 0.0, 1.0]

# ---------------------------------------------------------------- skeleton (rest = translations only)
JOINTS = [
    # name, parent, local translation
    ("pelvis", -1, [0.0, 0.85, 0.0]),
    ("spine", 0, [0.0, 0.12, 0.0]),
    ("chest", 1, [0.0, 0.20, 0.0]),
    ("neck", 2, [0.0, 0.20, 0.0]),
    ("head", 3, [0.0, 0.10, 0.0]),
    ("thigh_l", 0, [0.10, -0.05, 0.0]),
    ("shin_l", 5, [0.0, -0.42, 0.0]),
    ("foot_l", 6, [0.0, -0.30, 0.0]),
    ("toe_l", 7, [0.0, -0.06, 0.13]),
    ("thigh_r", 0, [-0.10, -0.05, 0.0]),
    ("shin_r", 9, [0.0, -0.42, 0.0]),
    ("foot_r", 10, [0.0, -0.30, 0.0]),
    ("toe_r", 11, [0.0, -0.06, 0.13]),
    ("upperarm_l", 2, [0.18, 0.15, 0.0]),
    ("forearm_l", 13, [0.0, -0.28, 0.0]),
    ("hand_l", 14, [0.0, -0.26, 0.0]),
    ("upperarm_r", 2, [-0.18, 0.15, 0.0]),
    ("forearm_r", 16, [0.0, -0.28, 0.0]),
    ("hand_r", 17, [0.0, -0.26, 0.0]),
]
N = len(JOINTS)
NAME = {j[0]: i for i, j in enumerate(JOINTS)}
THIGH, SHIN = 0.42, 0.30
ANKLE_H = 0.08  # 0.85 - 0.05 - 0.42 - 0.30
PELVIS_H = 0.76  # walking pelvis height (legs bent)

def rest_world():
    out = []
    for name, parent, t in JOINTS:
        out.append(t[:] if parent < 0 else v_add(out[parent], t))
    return out
REST = rest_world()

def forward_kinematics(root_t, local_q):
    """Model-space positions and rotations from a root translation and local rotations."""
    pos, rot = [None] * N, [None] * N
    for i, (name, parent, t) in enumerate(JOINTS):
        if parent < 0:
            pos[i] = root_t[:]
            rot[i] = local_q[i]
        else:
            rot[i] = q_mul(rot[parent], local_q[i])
            pos[i] = v_add(pos[parent], q_rotate(rot[parent], t))
    return pos, rot

# ---------------------------------------------------------------- walk generation
T_CYCLE = 1.0
STEP = 0.5
SPEED = 2.0 * STEP / T_CYCLE
STANCE = 0.6
LIFT = 0.12

def smootherstep(s): return s * s * s * (s * (s * 6.0 - 15.0) + 10.0)

def foot_target(t, phase_offset, side_x):
    """Ankle target (world) and contact flag for one foot."""
    u = t / T_CYCLE + phase_offset
    k = math.floor(u)
    phi = u - k
    plant_z = lambda kk: SPEED * T_CYCLE * (kk - phase_offset + STANCE * 0.5)
    if phi < STANCE:
        return [side_x, ANKLE_H, plant_z(k)]
    s = (phi - STANCE) / (1.0 - STANCE)
    z = plant_z(k) + (plant_z(k + 1) - plant_z(k)) * smootherstep(s)
    return [side_x, ANKLE_H + LIFT * math.sin(math.pi * s), z]

def two_bone_ik(hip, target, pole):
    """World rotations (thigh, shin) taking the rest -Y bones to reach target with the knee toward pole."""
    d_vec = v_sub(target, hip)
    d = min(v_len(d_vec), THIGH + SHIN - 1e-4)
    u = v_norm(d_vec)
    p = v_sub(pole, v_mul(u, v_dot(pole, u)))
    p = v_norm(p)
    cos_a = (THIGH * THIGH + d * d - SHIN * SHIN) / (2.0 * THIGH * d)
    a = math.acos(max(-1.0, min(1.0, cos_a)))
    knee = v_add(hip, v_mul(v_add(v_mul(u, math.cos(a)), v_mul(p, math.sin(a))), THIGH))
    thigh_dir = v_norm(v_sub(knee, hip))
    shin_dir = v_norm(v_sub(v_add(hip, v_mul(u, d)), knee))
    q_thigh = q_from_to([0.0, -1.0, 0.0], thigh_dir)
    # hinge: rotate the thigh frame about the knee axis so the shin follows
    cur = q_rotate(q_thigh, [0.0, -1.0, 0.0])
    q_shin = q_mul(q_from_to(cur, shin_dir), q_thigh)
    return q_thigh, q_shin

def walk_pose(t):
    root = [0.025 * math.cos(2.0 * math.pi * (t / T_CYCLE - 0.3)),
            PELVIS_H + 0.012 * math.cos(4.0 * math.pi * (t / T_CYCLE - 0.3)),
            SPEED * t]
    local = [IDENT[:] for _ in range(N)]
    pelvis_rot = q_axis_angle([0, 1, 0], 0.06 * math.sin(2.0 * math.pi * (t / T_CYCLE - 0.3)))
    local[0] = pelvis_rot
    local[NAME["spine"]] = q_axis_angle([0, 1, 0], -0.08 * math.sin(2.0 * math.pi * (t / T_CYCLE - 0.3)))
    local[NAME["chest"]] = q_axis_angle([1, 0, 0], 0.04)
    for side, off, sx in (("l", 0.0, 0.10), ("r", 0.5, -0.10)):
        hip = v_add(root, q_rotate(pelvis_rot, JOINTS[NAME["thigh_" + side]][2]))
        target = foot_target(t, off, sx)
        q_thigh_w, q_shin_w = two_bone_ik(hip, target, [0.0, 0.0, 1.0])
        local[NAME["thigh_" + side]] = q_mul(q_conj(pelvis_rot), q_thigh_w)
        local[NAME["shin_" + side]] = q_mul(q_conj(q_thigh_w), q_shin_w)
        local[NAME["foot_" + side]] = q_conj(q_shin_w)  # keep the foot flat (world identity)
        swing = -0.35 * math.cos(2.0 * math.pi * (t / T_CYCLE - off - 0.3))
        local[NAME["upperarm_" + side]] = q_axis_angle([1, 0, 0], -swing)
        local[NAME["forearm_" + side]] = q_axis_angle([1, 0, 0], -0.35 - 0.15 * max(0.0, swing))
    return root, local

def idle_pose(t):
    w = 2.0 * math.pi * t / 2.0
    root = [0.02 * math.sin(w), PELVIS_H + 0.07 + 0.004 * math.sin(2.0 * w), 0.0]
    local = [IDENT[:] for _ in range(N)]
    local[NAME["chest"]] = q_axis_angle([1, 0, 0], 0.03 + 0.02 * math.sin(2.0 * w))
    for side, sx, sz in (("l", 0.11, 0.05), ("r", -0.11, -0.05)):
        hip = v_add(root, JOINTS[NAME["thigh_" + side]][2])
        q_thigh_w, q_shin_w = two_bone_ik(hip, [sx, ANKLE_H, sz], [0.0, 0.0, 1.0])
        local[NAME["thigh_" + side]] = q_thigh_w
        local[NAME["shin_" + side]] = q_mul(q_conj(q_thigh_w), q_shin_w)
        local[NAME["foot_" + side]] = q_conj(q_shin_w)
        local[NAME["upperarm_" + side]] = q_axis_angle([0, 0, 1], (0.12 if side == "l" else -0.12))
        local[NAME["forearm_" + side]] = q_axis_angle([1, 0, 0], -0.25)
    return root, local

def check_pose(root, local, targets):
    pos, _ = forward_kinematics(root, local)
    for name, tgt in targets:
        err = v_len(v_sub(pos[NAME[name]], tgt))
        assert err < 1e-4, (name, err)

# ---------------------------------------------------------------- mesh (skinned capsules)
def build_mesh():
    positions, normals, joints, weights, indices = [], [], [], [], []
    def add_tube(j0, j1_pos, radius, parent_blend, child, radial=10, rings=8, cap_start=False, cap_end=False):
        a = REST[j0]
        b = j1_pos
        axis = v_sub(b, a)
        length = v_len(axis)
        ax = v_norm(axis)
        ref = [0.0, 0.0, 1.0] if abs(ax[2]) < 0.9 else [1.0, 0.0, 0.0]
        e1 = v_norm(v_cross(ax, ref))
        e2 = v_cross(ax, e1)
        base = len(positions)
        parent = JOINTS[j0][1]
        for r in range(rings + 1):
            u = r / rings
            center = v_add(a, v_mul(ax, length * u))
            for s in range(radial + 1):
                ang = 2.0 * math.pi * s / radial
                n = v_add(v_mul(e1, math.cos(ang)), v_mul(e2, math.sin(ang)))
                positions.append(v_add(center, v_mul(n, radius)))
                normals.append(n)
                infl = {j0: 1.0}
                if parent_blend and parent >= 0 and u < 0.25:
                    w = 0.5 * (1.0 - u / 0.25)
                    infl = {j0: 1.0 - w, parent: w}
                if child is not None and u > 0.75:
                    w = 0.5 * (u - 0.75) / 0.25
                    infl = {j0: 1.0 - w, child: w}
                items = sorted(infl.items(), key=lambda kv: -kv[1])[:4]
                js = [k for k, _ in items] + [0] * (4 - len(items))
                ws = [v for _, v in items] + [0.0] * (4 - len(items))
                total = sum(ws)
                joints.append(js)
                weights.append([w / total for w in ws])
        for r in range(rings):
            for s in range(radial):
                i0 = base + r * (radial + 1) + s
                i1 = i0 + radial + 1
                indices.extend([i0, i0 + 1, i1, i0 + 1, i1 + 1, i1])
        for cap, u, sign in ((cap_start, 0.0, -1.0), (cap_end, 1.0, 1.0)):
            if not cap:
                continue
            center = v_add(a, v_mul(ax, length * u))
            ci = len(positions)
            positions.append(center)
            normals.append(v_mul(ax, sign))
            ring = base + (0 if u == 0.0 else rings * (radial + 1))
            joints.append(joints[ring][:])
            weights.append(weights[ring][:])
            for s in range(radial):
                if sign < 0:
                    indices.extend([ci, ring + s + 1, ring + s])
                else:
                    indices.extend([ci, ring + s, ring + s + 1])
    def tip(j, length):
        return v_add(REST[j], [0.0, -length, 0.0])
    C = NAME
    add_tube(C["pelvis"], REST[C["spine"]], 0.13, False, C["spine"], cap_start=True)
    add_tube(C["spine"], REST[C["chest"]], 0.14, True, C["chest"])
    add_tube(C["chest"], REST[C["neck"]], 0.15, True, C["neck"])
    add_tube(C["neck"], REST[C["head"]], 0.05, True, C["head"])
    add_tube(C["head"], v_add(REST[C["head"]], [0.0, 0.22, 0.0]), 0.10, True, None, cap_end=True)
    for s in ("l", "r"):
        add_tube(C["thigh_" + s], REST[C["shin_" + s]], 0.075, True, C["shin_" + s], cap_start=True)
        add_tube(C["shin_" + s], REST[C["foot_" + s]], 0.06, True, C["foot_" + s])
        add_tube(C["foot_" + s], REST[C["toe_" + s]], 0.045, True, C["toe_" + s])
        add_tube(C["toe_" + s], v_add(REST[C["toe_" + s]], [0.0, 0.0, 0.07]), 0.03, True, None, cap_end=True)
        add_tube(C["upperarm_" + s], REST[C["forearm_" + s]], 0.05, True, C["forearm_" + s], cap_start=True)
        add_tube(C["forearm_" + s], REST[C["hand_" + s]], 0.045, True, C["hand_" + s])
        add_tube(C["hand_" + s], tip(C["hand_" + s], 0.12), 0.035, True, None, cap_end=True)
    return positions, normals, joints, weights, indices

# ---------------------------------------------------------------- glTF writer
class Buf:
    def __init__(self):
        self.data = bytearray()
        self.views, self.accessors = [], []
    def add(self, fmt, rows, comp, typ, count, minmax=False, target=None):
        while len(self.data) % 4:
            self.data.append(0)
        off = len(self.data)
        for r in rows:
            self.data += struct.pack(fmt, *r) if isinstance(r, (list, tuple)) else struct.pack(fmt, r)
        view = {"buffer": 0, "byteOffset": off, "byteLength": len(self.data) - off}
        if target:
            view["target"] = target
        self.views.append(view)
        acc = {"bufferView": len(self.views) - 1, "componentType": comp, "count": count, "type": typ}
        if minmax:
            cols = len(rows[0]) if isinstance(rows[0], (list, tuple)) else 1
            if cols == 1:
                acc["min"], acc["max"] = [min(rows)], [max(rows)]
            else:
                acc["min"] = [min(r[c] for r in rows) for c in range(cols)]
                acc["max"] = [max(r[c] for r in rows) for c in range(cols)]
        self.accessors.append(acc)
        return len(self.accessors) - 1

def round_list(v, n=6): return [round(x, n) for x in v]

def main(out_path):
    positions, normals, joints, weights, indices = build_mesh()
    buf = Buf()
    a_pos = buf.add("<3f", positions, 5126, "VEC3", len(positions), minmax=True, target=34962)
    a_nrm = buf.add("<3f", normals, 5126, "VEC3", len(normals), target=34962)
    a_jnt = buf.add("<4H", joints, 5123, "VEC4", len(joints), target=34962)
    a_wgt = buf.add("<4f", weights, 5126, "VEC4", len(weights), target=34962)
    a_idx = buf.add("<I", indices, 5125, "SCALAR", len(indices), target=34963)
    ibm = []
    for p in REST:  # column-major inverse of a pure translation
        ibm.append([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -p[0], -p[1], -p[2], 1])
    a_ibm = buf.add("<16f", ibm, 5126, "MAT4", N)

    fps = 30
    animations = []
    for clip_name, pose_fn, duration in (("walk", walk_pose, 2.0), ("idle", idle_pose, 2.0)):
        frames = int(round(duration * fps)) + 1
        times = [i / fps for i in range(frames)]
        poses = [pose_fn(t) for t in times]
        if clip_name == "walk":
            for t, (root, local) in zip(times, poses):
                check_pose(root, local, [("foot_l", foot_target(t, 0.0, 0.10)), ("foot_r", foot_target(t, 0.5, -0.10))])
        a_time = buf.add("<f", times, 5126, "SCALAR", frames, minmax=True)
        samplers, channels = [], []
        a_root = buf.add("<3f", [p[0] for p in poses], 5126, "VEC3", frames)
        samplers.append({"input": a_time, "output": a_root, "interpolation": "LINEAR"})
        channels.append({"sampler": 0, "target": {"node": 0, "path": "translation"}})
        for j in range(N):
            rots = []
            prev = None
            for _, local in poses:
                q = q_norm(local[j])
                if prev is not None and sum(a * b for a, b in zip(prev, q)) < 0.0:
                    q = [-x for x in q]
                rots.append(q)
                prev = q
            a_rot = buf.add("<4f", rots, 5126, "VEC4", frames)
            samplers.append({"input": a_time, "output": a_rot, "interpolation": "LINEAR"})
            channels.append({"sampler": len(samplers) - 1, "target": {"node": j, "path": "rotation"}})
        animations.append({"name": clip_name, "samplers": samplers, "channels": channels})

    nodes = []
    for i, (name, parent, t) in enumerate(JOINTS):
        node = {"name": name, "translation": round_list(t)}
        kids = [k for k, jj in enumerate(JOINTS) if jj[1] == i]
        if kids:
            node["children"] = kids
        nodes.append(node)
    nodes.append({"name": "walker_body", "mesh": 0, "skin": 0})
    doc = {
        "asset": {"version": "2.0", "generator": "YunReal make_walker.py (P2 motion sample)"},
        "scene": 0,
        "scenes": [{"nodes": [0, N]}],
        "nodes": nodes,
        "meshes": [{"name": "walker_body", "primitives": [{
            "attributes": {"POSITION": a_pos, "NORMAL": a_nrm, "JOINTS_0": a_jnt, "WEIGHTS_0": a_wgt},
            "indices": a_idx, "material": 0}]}],
        "materials": [{"name": "walker_skin", "pbrMetallicRoughness": {
            "baseColorFactor": [0.78, 0.62, 0.48, 1.0], "metallicFactor": 0.0, "roughnessFactor": 0.7}}],
        "skins": [{"name": "walker_skin", "joints": list(range(N)), "skeleton": 0, "inverseBindMatrices": a_ibm}],
        "animations": animations,
        "buffers": [{"byteLength": len(buf.data),
                     "uri": "data:application/octet-stream;base64," + base64.b64encode(bytes(buf.data)).decode()}],
        "bufferViews": buf.views,
        "accessors": buf.accessors,
    }
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, separators=(",", ":"))
        f.write("\n")
    print(f"{out_path}: {len(positions)} vertices, {len(indices) // 3} triangles, {N} joints, "
          f"{len(buf.data)} buffer bytes")

if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "walker.gltf")
