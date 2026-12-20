"""Item 202 (Phase D1-a): MPFB2 / MakeHuman CC0 base -> Character Conditioner source JSON.

Reads the MPFB2 base mesh (base.obj, hm08 topology), a standard rig (rig.<name>.json) and its
weights (weights.<name>.json) and writes one JSON the engine's `character.condition` MCP tool
reads (yr::animation::CharacterSource):

  positions   body vertices only (helper / joint-cube geometry dropped), source units (decimeters, Y up)
  triangles   body quads split along the shorter diagonal
  joints      name, parent index, head and tail (joint cube means, MPFB "CUBE" / "MEAN" / "VERTEX")
  influences  per vertex [[joint, weight], ...] (all of them; the conditioner keeps the top 4)

The source files stay outside the work tree (CC0, pinned commit). Only this script and the
conditioned output are committed. Usage:

  python -I tools/character_conditioner/mpfb_extract.py --src <dir with base.obj + rig/weights json>
      --rig game_engine --out <file>.source.json [--commit <mpfb2 sha>]
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import sys

MPFB2_REPO = "https://github.com/makehumancommunity/mpfb2"


def sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def read_obj(path: str):
    verts: list[tuple[float, float, float]] = []
    groups: dict[str, list[list[int]]] = {}
    group = "default"
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            if line.startswith("v "):
                x, y, z = (float(t) for t in line.split()[1:4])
                verts.append((x, y, z))
            elif line.startswith("g "):
                group = line.split()[1]
            elif line.startswith("f "):
                idx = [int(t.split("/")[0]) - 1 for t in line.split()[1:]]
                groups.setdefault(group, []).append(idx)
    return verts, groups


def mean(points):
    n = len(points)
    return [sum(p[k] for p in points) / n for k in range(3)]


def dist2(a, b):
    return sum((a[k] - b[k]) ** 2 for k in range(3))


def locate(spec: dict, verts, groups) -> list[float]:
    strategy = spec.get("strategy", "CUBE")
    if strategy == "CUBE":
        name = spec["cube_name"]
        if name not in groups:
            raise ValueError(f"joint cube {name} not in base.obj")
        ids = sorted({i for face in groups[name] for i in face})
        return mean([verts[i] for i in ids])
    if strategy == "MEAN":
        return mean([verts[i] for i in spec["vertex_indices"]])
    if strategy == "VERTEX":
        return list(verts[spec["vertex_index"]])
    raise ValueError(f"unknown joint strategy {strategy}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--src", required=True, help="folder with base.obj, rig.<rig>.json, weights.<rig>.json")
    ap.add_argument("--rig", default="game_engine")
    ap.add_argument("--out", required=True)
    ap.add_argument("--commit", default="", help="MPFB2 commit the files were taken from (provenance)")
    args = ap.parse_args()

    obj_path = os.path.join(args.src, "base.obj")
    rig_path = os.path.join(args.src, f"rig.{args.rig}.json")
    w_path = os.path.join(args.src, f"weights.{args.rig}.json")
    verts, groups = read_obj(obj_path)
    with open(rig_path, "r", encoding="utf-8") as f:
        rig = json.load(f)
    with open(w_path, "r", encoding="utf-8") as f:
        wdoc = json.load(f)

    body_faces = groups.get("body")
    if not body_faces:
        raise SystemExit("base.obj has no 'body' group")
    used = sorted({i for face in body_faces for i in face})
    remap = {old: new for new, old in enumerate(used)}
    positions = [list(verts[i]) for i in used]

    triangles: list[list[int]] = []
    for face in body_faces:
        f = [remap[i] for i in face]
        if len(f) == 3:
            triangles.append(f)
        elif len(f) == 4:
            a, b, c, d = f
            # Shorter diagonal keeps the quads' folds symmetric (hm08 is mirror symmetric).
            if dist2(positions[a], positions[c]) <= dist2(positions[b], positions[d]):
                triangles += [[a, b, c], [a, c, d]]
            else:
                triangles += [[a, b, d], [b, c, d]]
        else:
            for k in range(1, len(f) - 1):
                triangles.append([f[0], f[k], f[k + 1]])

    # Joints in parent-before-child order (MPFB lists them alphabetically).
    names = list(rig.keys())
    order: list[str] = []
    placed: set[str] = set()
    while len(order) < len(names):
        progressed = False
        for n in names:
            if n in placed:
                continue
            parent = rig[n].get("parent", "")
            if not parent or parent in placed:
                order.append(n)
                placed.add(n)
                progressed = True
        if not progressed:
            raise SystemExit("rig has a parent cycle or an unknown parent")
    index = {n: i for i, n in enumerate(order)}
    joints = []
    for n in order:
        b = rig[n]
        parent = b.get("parent", "")
        joints.append({
            "name": n,
            "parent": index[parent] if parent else -1,
            "head": locate(b["head"], verts, groups),
            "tail": locate(b["tail"], verts, groups),
        })

    influences: list[list[list[float]]] = [[] for _ in positions]
    dropped_helper = 0
    for bone, pairs in wdoc["weights"].items():
        if bone not in index:
            continue
        j = index[bone]
        for vi, w in pairs:
            if vi in remap:
                if w > 0.0 and math.isfinite(w):
                    influences[remap[vi]].append([j, w])
            else:
                dropped_helper += 1
    for inf in influences:
        inf.sort(key=lambda p: -p[1])

    doc = {
        "name": f"mpfb2_hm08_{args.rig}",
        "unit_scale": 0.1,  # MakeHuman base.obj is in decimeters
        "up": "y",
        "forward": "+z",
        "license": {
            "spdx": "CC0-1.0",
            "author": "MakeHuman team (MPFB2 assets)",
            "source_url": f"{MPFB2_REPO}/tree/{args.commit or 'master'}/src/mpfb/data",
            "title": f"MPFB2 hm08 base mesh + {args.rig} rig/weights",
        },
        "files": [
            {"path": f"3dobjs/base.obj", "sha256": sha256(obj_path)},
            {"path": f"rigs/standard/rig.{args.rig}.json", "sha256": sha256(rig_path)},
            {"path": f"rigs/standard/weights.{args.rig}.json", "sha256": sha256(w_path)},
        ],
        "positions": positions,
        "triangles": triangles,
        "joints": joints,
        "influences": influences,
    }
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(doc, f, separators=(",", ":"))
    unweighted = sum(1 for inf in influences if not inf)
    max_inf = max(len(inf) for inf in influences)
    print(json.dumps({"vertices": len(positions), "triangles": len(triangles), "joints": len(joints),
                      "unweighted": unweighted, "max_influences": max_inf,
                      "helper_weights_dropped": dropped_helper}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
