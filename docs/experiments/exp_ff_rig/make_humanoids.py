"""자동 리깅 샘플 생성기: T 포즈·A 포즈 휴머노이드 정적 메시(.glb)와 수작업 기준(.rigref.json).

결정적 출력(난수 없음). 사용: python make_humanoids.py <out_dir>
- 좌표: Y 위, 캐릭터 정면 +Z, 왼쪽 +X, 단위 m. 발바닥 y = 0.
- 몸은 테이퍼 캡슐들의 부드러운 합집합(다항식 smooth-min) SDF이고, 표면은 naive surface nets로
  뽑는다(셀마다 정점 1개, 부호가 바뀌는 격자 변마다 사각형 1개). 하나의 닫힌 표면이 된다.
- 기준 관절 위치는 아래 표에 손으로 적은 값이다(본 롤 규약은 REPORT.md 4.2절). 정점마다
  정답 부위 레이블(몸통·머리 0, 왼팔 1, 오른팔 2, 왼다리 3, 오른다리 4)은 그 정점에서 SDF가
  가장 작은 캡슐의 부위다.
"""
import json
import math
import os
import struct
import sys

PARTS = ["torso", "arm_l", "arm_r", "leg_l", "leg_r"]
SMOOTH_K = 0.02

def v_add(a, b): return (a[0] + b[0], a[1] + b[1], a[2] + b[2])
def v_sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def v_mul(a, s): return (a[0] * s, a[1] * s, a[2] * s)
def v_dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def v_len(a): return math.sqrt(v_dot(a, a))
def v_lerp(a, b, t): return v_add(a, v_mul(v_sub(b, a), t))
def mirror(p): return (-p[0], p[1], p[2])

# ---------------------------------------------------------------- characters
def character_t():
    """T 포즈, 키 1.78 m, 마른 체형."""
    J = {
        "pelvis": (0.0, 0.95, 0.0),
        "thigh_l": (0.09, 0.92, 0.0), "shin_l": (0.095, 0.50, 0.01), "foot_l": (0.10, 0.08, -0.01), "toe_l": (0.105, 0.03, 0.12),
        "upperarm_l": (0.19, 1.44, -0.01), "forearm_l": (0.49, 1.44, -0.02), "hand_l": (0.74, 1.44, -0.01),
        "neck": (0.0, 1.50, -0.01), "head": (0.0, 1.58, 0.0),
    }
    tips = {"head_top": (0.0, 1.78, 0.01), "hand_tip_l": (0.93, 1.44, 0.0), "toe_tip_l": (0.105, 0.03, 0.20)}
    caps = [
        # (a, b, r_a, r_b, part)
        ((-0.10, 0.96, 0.0), (0.10, 0.96, 0.0), 0.12, 0.12, 0),          # hips block
        ((0.0, 0.98, -0.01), (0.0, 1.30, -0.01), 0.125, 0.135, 0),       # abdomen
        ((-0.08, 1.35, -0.01), (0.08, 1.35, -0.01), 0.125, 0.125, 0),    # chest
        ((0.0, 1.43, -0.01), (0.0, 1.60, 0.0), 0.05, 0.05, 0),           # neck
        ((0.0, 1.645, 0.01), (0.0, 1.685, 0.01), 0.095, 0.095, 0),       # head
    ]
    for side, sg, p in (("l", 1.0, 1), ("r", -1.0, 2)):
        f = (lambda q: q) if sg > 0 else mirror
        caps += [
            (f((0.05, 1.42, -0.01)), f((0.19, 1.44, -0.01)), 0.075, 0.065, 0),   # shoulder (deltoid)
            (f(J["upperarm_l"]), f(J["forearm_l"]), 0.05, 0.042, p),
            (f(J["forearm_l"]), f(J["hand_l"]), 0.04, 0.03, p),
            (f(J["hand_l"]), f((0.90, 1.44, 0.0)), 0.03, 0.022, p),
        ]
    for side, sg, p in (("l", 1.0, 3), ("r", -1.0, 4)):
        f = (lambda q: q) if sg > 0 else mirror
        caps += [
            (f(J["thigh_l"]), f(J["shin_l"]), 0.085, 0.055, p),
            (f(J["shin_l"]), f(J["foot_l"]), 0.052, 0.036, p),
            (f((0.10, 0.045, -0.06)), f((0.105, 0.035, 0.165)), 0.042, 0.032, p),  # foot
        ]
    return "humanoid_t", 1.78, J, tips, caps

def character_a():
    """A 포즈(팔이 몸통에서 35도), 키 1.62 m, 통통한 체형, 다리 간격 좁음."""
    sh = (0.19, 1.31, -0.01)
    d = (math.sin(math.radians(35.0)), -math.cos(math.radians(35.0)), 0.0)
    el = v_add(sh, v_mul(d, 0.27))
    wr = v_add(el, v_mul(d, 0.23))
    tip = v_add(wr, v_mul(d, 0.17))
    J = {
        "pelvis": (0.0, 0.86, 0.0),
        "thigh_l": (0.095, 0.83, 0.0), "shin_l": (0.09, 0.45, 0.015), "foot_l": (0.095, 0.075, -0.01), "toe_l": (0.10, 0.03, 0.11),
        "upperarm_l": sh, "forearm_l": el, "hand_l": wr,
        "neck": (0.0, 1.37, -0.01), "head": (0.0, 1.445, 0.0),
    }
    tips = {"head_top": (0.0, 1.62, 0.01), "hand_tip_l": tip, "toe_tip_l": (0.10, 0.03, 0.185)}
    caps = [
        ((-0.10, 0.885, 0.0), (0.10, 0.885, 0.0), 0.12, 0.12, 0),
        ((0.0, 0.89, -0.01), (0.0, 1.18, -0.01), 0.15, 0.155, 0),
        ((-0.07, 1.22, -0.01), (0.07, 1.22, -0.01), 0.145, 0.145, 0),
        ((0.0, 1.30, -0.01), (0.0, 1.46, 0.0), 0.058, 0.055, 0),
        ((0.0, 1.50, 0.01), (0.0, 1.53, 0.01), 0.09, 0.09, 0),
    ]
    for sg, p in ((1.0, 1), (-1.0, 2)):
        f = (lambda q: q) if sg > 0 else mirror
        caps += [
            (f((0.05, 1.29, -0.01)), f((0.18, 1.31, -0.01)), 0.075, 0.068, 0),
            (f(sh), f(el), 0.056, 0.046, p),
            (f(el), f(wr), 0.044, 0.033, p),
            (f(wr), f(v_add(wr, v_mul(d, 0.15))), 0.033, 0.024, p),
        ]
    for sg, p in ((1.0, 3), (-1.0, 4)):
        f = (lambda q: q) if sg > 0 else mirror
        caps += [
            (f(J["thigh_l"]), f(J["shin_l"]), 0.092, 0.06, p),
            (f(J["shin_l"]), f(J["foot_l"]), 0.056, 0.038, p),
            (f((0.095, 0.042, -0.06)), f((0.10, 0.034, 0.152)), 0.042, 0.032, p),
        ]
    return "humanoid_a", 1.62, J, tips, caps

def full_joints(J):
    """19 joints in the walker order; right side mirrored; spine/chest by the role convention."""
    pelvis, neck = J["pelvis"], J["neck"]
    out = {"pelvis": pelvis, "spine": v_lerp(pelvis, neck, 0.25), "chest": v_lerp(pelvis, neck, 0.6), "neck": neck,
           "head": J["head"]}
    for base in ("thigh", "shin", "foot", "toe", "upperarm", "forearm", "hand"):
        out[base + "_l"] = J[base + "_l"]
        out[base + "_r"] = mirror(J[base + "_l"])
    order = ["pelvis", "spine", "chest", "neck", "head", "thigh_l", "shin_l", "foot_l", "toe_l", "thigh_r", "shin_r",
             "foot_r", "toe_r", "upperarm_l", "forearm_l", "hand_l", "upperarm_r", "forearm_r", "hand_r"]
    return {k: [round(c, 6) for c in out[k]] for k in order}

# ---------------------------------------------------------------- SDF + surface nets
def capsule_sdf(p, c):
    a, b, ra, rb, _ = c
    ab = v_sub(b, a)
    l2 = v_dot(ab, ab)
    t = 0.0 if l2 == 0.0 else max(0.0, min(1.0, v_dot(v_sub(p, a), ab) / l2))
    q = v_add(a, v_mul(ab, t))
    return v_len(v_sub(p, q)) - (ra + (rb - ra) * t)

def smin(a, b, k):
    h = max(k - abs(a - b), 0.0) / k
    return min(a, b) - h * h * k * 0.25

def field_at(p, caps):
    d = 1.0
    for c in caps:
        d = smin(d, capsule_sdf(p, c), SMOOTH_K)
    return d

def build_grid(caps, h):
    lo = [min(min(c[0][i] - c[2], c[1][i] - c[3]) for c in caps) - 3 * h for i in range(3)]
    hi = [max(max(c[0][i] + c[2], c[1][i] + c[3]) for c in caps) + 3 * h for i in range(3)]
    n = [int(math.ceil((hi[i] - lo[i]) / h)) + 1 for i in range(3)]
    nx, ny, nz = n
    f = [1.0] * (nx * ny * nz)
    pad = SMOOTH_K + 2 * h
    for c in caps:
        cl = [min(c[0][i] - c[2], c[1][i] - c[3]) - pad for i in range(3)]
        ch = [max(c[0][i] + c[2], c[1][i] + c[3]) + pad for i in range(3)]
        i0 = [max(0, int((cl[i] - lo[i]) / h)) for i in range(3)]
        i1 = [min(n[i] - 1, int((ch[i] - lo[i]) / h) + 1) for i in range(3)]
        for k in range(i0[2], i1[2] + 1):
            z = lo[2] + k * h
            for j in range(i0[1], i1[1] + 1):
                y = lo[1] + j * h
                row = (k * ny + j) * nx
                for i in range(i0[0], i1[0] + 1):
                    idx = row + i
                    f[idx] = smin(f[idx], capsule_sdf((lo[0] + i * h, y, z), c), SMOOTH_K)
    return lo, n, f

def surface_nets(lo, n, f, h, caps):
    nx, ny, nz = n
    def F(i, j, k): return f[(k * ny + j) * nx + i]
    def P(i, j, k): return (lo[0] + i * h, lo[1] + j * h, lo[2] + k * h)
    corners = [(dx, dy, dz) for dz in (0, 1) for dy in (0, 1) for dx in (0, 1)]
    edges = [(a, b) for a in range(8) for b in range(a + 1, 8)
             if sum(abs(corners[a][t] - corners[b][t]) for t in range(3)) == 1]
    cell_vertex = {}
    positions = []
    for k in range(nz - 1):
        for j in range(ny - 1):
            for i in range(nx - 1):
                vals = [F(i + c[0], j + c[1], k + c[2]) for c in corners]
                inside = [v < 0.0 for v in vals]
                if all(inside) or not any(inside):
                    continue
                acc = (0.0, 0.0, 0.0)
                cnt = 0
                for a, b in edges:
                    if inside[a] == inside[b]:
                        continue
                    t = vals[a] / (vals[a] - vals[b])
                    pa = P(i + corners[a][0], j + corners[a][1], k + corners[a][2])
                    pb = P(i + corners[b][0], j + corners[b][1], k + corners[b][2])
                    acc = v_add(acc, v_lerp(pa, pb, t))
                    cnt += 1
                cell_vertex[(i, j, k)] = len(positions)
                positions.append(v_mul(acc, 1.0 / cnt))
    indices = []
    # Edge along axis a from grid point (i, j, k): the four cells around it share the edge.
    for k in range(1, nz - 1):
        for j in range(1, ny - 1):
            for i in range(1, nx - 1):
                f0 = F(i, j, k)
                for axis in range(3):
                    di = (1 if axis == 0 else 0, 1 if axis == 1 else 0, 1 if axis == 2 else 0)
                    if i + di[0] >= nx or j + di[1] >= ny or k + di[2] >= nz:
                        continue
                    f1 = F(i + di[0], j + di[1], k + di[2])
                    if (f0 < 0.0) == (f1 < 0.0):
                        continue
                    if axis == 0:
                        cells = [(i, j - 1, k - 1), (i, j, k - 1), (i, j, k), (i, j - 1, k)]
                    elif axis == 1:
                        cells = [(i - 1, j, k - 1), (i - 1, j, k), (i, j, k), (i, j, k - 1)]
                    else:
                        cells = [(i - 1, j - 1, k), (i, j - 1, k), (i, j, k), (i - 1, j, k)]
                    q = [cell_vertex.get(c) for c in cells]
                    if None in q:
                        continue
                    if f0 < 0.0:  # inside -> outside along +axis: keep this winding
                        tris = [(q[0], q[1], q[2]), (q[0], q[2], q[3])]
                    else:
                        tris = [(q[0], q[2], q[1]), (q[0], q[3], q[2])]
                    for t in tris:
                        indices.extend(t)
    return positions, indices

def fix_winding(positions, indices, caps):
    """Makes every triangle face along the SDF gradient (outwards); returns the flip count."""
    flips = 0
    e = 1e-3
    for t in range(0, len(indices), 3):
        a, b, c = (positions[indices[t + k]] for k in range(3))
        nrm = (
            (b[1] - a[1]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[1] - a[1]),
            (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]),
            (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]),
        )
        m = v_mul(v_add(v_add(a, b), c), 1.0 / 3.0)
        g = tuple(field_at(v_add(m, tuple(e if s == ax else 0.0 for s in range(3))), caps) -
                  field_at(v_sub(m, tuple(e if s == ax else 0.0 for s in range(3))), caps) for ax in range(3))
        if v_dot(nrm, g) < 0.0:
            indices[t + 1], indices[t + 2] = indices[t + 2], indices[t + 1]
            flips += 1
    return flips

def vertex_normals(positions, caps):
    e = 1e-3
    out = []
    for p in positions:
        g = tuple(field_at(v_add(p, tuple(e if s == ax else 0.0 for s in range(3))), caps) -
                  field_at(v_sub(p, tuple(e if s == ax else 0.0 for s in range(3))), caps) for ax in range(3))
        l = v_len(g)
        out.append(v_mul(g, 1.0 / l) if l > 1e-12 else (0.0, 1.0, 0.0))
    return out

def part_labels(positions, caps):
    out = []
    for p in positions:
        best = min(range(len(caps)), key=lambda i: capsule_sdf(p, caps[i]))
        out.append(caps[best][4])
    return out

# ---------------------------------------------------------------- GLB writer
def write_glb(path, name, positions, normals, indices):
    blob = bytearray()
    views, accessors = [], []
    def add(fmt, rows, comp, typ, target, minmax=False):
        while len(blob) % 4:
            blob.append(0)
        off = len(blob)
        for r in rows:
            blob.extend(struct.pack(fmt, *r) if isinstance(r, tuple) else struct.pack(fmt, r))
        views.append({"buffer": 0, "byteOffset": off, "byteLength": len(blob) - off, "target": target})
        acc = {"bufferView": len(views) - 1, "componentType": comp, "count": len(rows), "type": typ}
        if minmax:
            acc["min"] = [min(r[c] for r in rows) for c in range(3)]
            acc["max"] = [max(r[c] for r in rows) for c in range(3)]
        accessors.append(acc)
        return len(accessors) - 1
    a_pos = add("<3f", positions, 5126, "VEC3", 34962, True)
    a_nrm = add("<3f", normals, 5126, "VEC3", 34962)
    a_idx = add("<I", indices, 5125, "SCALAR", 34963)
    while len(blob) % 4:
        blob.append(0)
    doc = {
        "asset": {"version": "2.0", "generator": "YunReal make_humanoids.py (auto rig sample)"},
        "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"name": name, "mesh": 0}],
        "meshes": [{"name": name, "primitives": [{"attributes": {"POSITION": a_pos, "NORMAL": a_nrm}, "indices": a_idx, "material": 0}]}],
        "materials": [{"name": name + "_skin", "pbrMetallicRoughness": {"baseColorFactor": [0.78, 0.62, 0.48, 1.0], "metallicFactor": 0.0, "roughnessFactor": 0.7}}],
        "buffers": [{"byteLength": len(blob)}], "bufferViews": views, "accessors": accessors,
    }
    js = json.dumps(doc, separators=(",", ":")).encode()
    while len(js) % 4:
        js += b" "
    total = 12 + 8 + len(js) + 8 + len(blob)
    with open(path, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, total))
        f.write(struct.pack("<II", len(js), 0x4E4F534A))
        f.write(js)
        f.write(struct.pack("<II", len(blob), 0x004E4942))
        f.write(bytes(blob))

def main(out_dir):
    os.makedirs(out_dir, exist_ok=True)
    h = 0.011
    for make in (character_t, character_a):
        name, height, J, tips, caps = make()
        lo, n, f = build_grid(caps, h)
        positions, indices = surface_nets(lo, n, f, h, caps)
        flips = fix_winding(positions, indices, caps)
        normals = vertex_normals(positions, caps)
        labels = part_labels(positions, caps)
        positions = [tuple(round(c, 6) for c in p) for p in positions]
        write_glb(os.path.join(out_dir, name + ".glb"), name, positions, normals, indices)
        ref = {
            "format": "yunreal.rig_reference.v1",
            "name": name,
            "height": height,
            "joints": full_joints(J),
            "tips": {k: [round(c, 6) for c in v] for k, v in tips.items()},
            "parts": PARTS,
            "vertex_parts": labels,
        }
        with open(os.path.join(out_dir, name + ".rigref.json"), "w", encoding="utf-8", newline="\n") as fo:
            json.dump(ref, fo, separators=(",", ":"))
            fo.write("\n")
        print(f"{name}: grid {n}, {len(positions)} vertices, {len(indices) // 3} triangles, {flips} winding flips")

if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else ".")
