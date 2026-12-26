"""Phase J-3 test fixture: the base character GLB warped to other body measurements, only to have bodies to
check refitted garments on (track J-2 owns real body morphs). Writes <out>/<name>.glb, .character.json and
.measurements.json (measured on the warped mesh, not the request).
  python -P body_variant.py --character base.character.json --out dir --name tall --ratio height=1.08 inseam=1.1"""
import argparse
import json
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "..", "packs", "garment", "tools"))
from body_measure import ARM, SHARED, measure, read_character, shared_measurements  # noqa: E402


def warp(base, r):
    """(vertices, joints) of the base body with these ratios applied."""
    v, vj, vw, names, jp, _, body, extra, have = base
    j = dict(zip(names, jp))
    crotch, waist = extra["crotch_height"] / 100, extra["waist_height"] / 100
    crotch1 = crotch * r["inseam"]
    torso = (have["height"] * r["height"] - crotch1) / (have["height"] - crotch)
    lift = lambda y: np.where(y < crotch, y * r["inseam"], crotch1 + (y - crotch) * torso)
    neck_y, sh = j["neck_01"][1], j["upperarm_l"]
    bust = (body["height"] - body["head_l"] - body["vert_bust_line"]) / 100
    hip = waist - body["hips_line"] / 100
    half = 1 + 0.5 * (r["hip"] - 1)
    ys = [0.1, j["calf_l"][1], crotch, hip, waist, bust, sh[1], neck_y + 0.02, neck_y + 0.09]
    sx = [1, half, r["hip"], r["hip"], r["waist"], r["chest"], r["shoulder_width"], r["neck"], 1]
    sz = [1, half, r["hip"], r["hip"], r["waist"], r["chest"], 0.5 + 0.5 * r["chest"], r["neck"], 1]
    zc = np.interp(v[:, 1], ys, [j["foot_l"][2], j["calf_l"][2], extra["centre_z"] / 100, extra["centre_z"] / 100,
                                 extra["centre_z"] / 100, sh[2], sh[2], j["neck_01"][2], j["head"][2]])

    def trunk(p, z):
        return np.stack([p[:, 0] * np.interp(p[:, 1], ys, sx), lift(p[:, 1]), z + (p[:, 2] - z) * np.interp(p[:, 1], ys, sz)], 1)

    out = trunk(v, zc)
    joints = trunk(jp, np.interp(jp[:, 1], ys, np.interp(ys, v[np.argsort(v[:, 1]), 1], zc[np.argsort(v[:, 1])])))
    is_arm = np.array([any(k in n for k in ARM[1:]) for n in names])
    w_arm = (is_arm[vj] * vw).sum(1)
    limb = 1 + 0.5 * (r["chest"] - 1)
    for s in ("l", "r"):
        a, e = j[f"upperarm_{s}"], j[f"lowerarm_{s}"]
        axis = (e - a) / np.linalg.norm(e - a)
        a1 = joints[names.index(f"upperarm_{s}")].copy()

        def arm(p, a=a, a1=a1, axis=axis):
            d = p - a
            along = (d @ axis)[:, None] * axis
            return a1 + along * r["arm_length"] + (d - along) * limb

        side = np.array([n.endswith(f"_{s}") for n in names])
        w = np.where((v[:, 0] > 0) == (s == "l"), w_arm, 0)[:, None]
        out = out * (1 - w) + arm(v) * w
        joints[is_arm & side] = arm(jp[is_arm & side])
    return out, joints


def write(base_glb, path, v, joints, names, parents):
    data = bytearray(open(base_glb, "rb").read())
    n = struct.unpack_from("<I", data, 12)[0]
    g = json.loads(data[20:20 + n])
    blob = bytearray(data[20 + n + 8:])

    def put(i, arr):
        a = g["accessors"][i]
        view = g["bufferViews"][a["bufferView"]]
        raw = arr.astype("<f4")
        size, off = raw.shape[1] * 4, view.get("byteOffset", 0) + a.get("byteOffset", 0)
        stride = view.get("byteStride") or size
        for k in range(len(raw)):
            blob[off + k * stride: off + k * stride + size] = raw[k].tobytes()
        if "min" in a:
            a["min"], a["max"] = raw.min(0).tolist(), raw.max(0).tolist()

    prim = g["meshes"][0]["primitives"][0]["attributes"]
    put(prim["POSITION"], v)
    skin = g["skins"][0]
    ibm = np.tile(np.eye(4), (len(joints), 1, 1))
    ibm[:, 3, :3] = -joints  # column major, rest rotations are identity
    put(skin["inverseBindMatrices"], ibm.reshape(-1, 16))
    local = {skin["joints"][k]: joints[k] - (joints[p] if p >= 0 else 0) for k, p in enumerate(parents)}
    old = {i: np.array(g["nodes"][i].get("translation", [0, 0, 0]), float) for i in local}
    done = set()
    for anim in g["animations"]:
        for ch in anim["channels"]:
            t, s = ch["target"], anim["samplers"][ch["sampler"]]["output"]
            if t["path"] != "translation" or t.get("node") not in local or s in done:
                continue
            done.add(s)
            a = g["accessors"][s]
            view = g["bufferViews"][a["bufferView"]]
            off = view.get("byteOffset", 0) + a.get("byteOffset", 0)
            keys = np.frombuffer(bytes(blob[off: off + a["count"] * 12]), "<f4").reshape(-1, 3)
            was, now = old[t["node"]], local[t["node"]]
            scale = now[1] / was[1] if abs(was[1]) > 0.3 else 1.0  # the pelvis bob scales with the leg
            put(s, now + (keys - was) * scale)
    for i, p in local.items():
        g["nodes"][i]["translation"] = p.tolist()
    text = json.dumps(g, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    with open(path, "wb") as f:
        f.write(struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(blob)) + struct.pack("<I4s", len(text), b"JSON") + text +
                struct.pack("<I4s", len(blob), b"BIN\0") + blob)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--character", required=True, help="base .character.json")
    ap.add_argument("--out", required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--ratio", nargs="+", default=[], metavar="key=ratio")
    a = ap.parse_args()
    with open(a.character, encoding="utf-8") as f:
        desc = json.load(f)
    glb = os.path.join(os.path.dirname(a.character), desc["rig"])
    v, vj, vw, names, jp, parents, _ = read_character(glb)
    body, extra = measure(glb)
    have = shared_measurements(glb, body, extra)
    base = (v.astype(float), vj, vw, names, jp, parents, body, extra, have)
    ask = {k: 1.0 for k in SHARED}
    ask.update((k, float(x)) for k, x in (s.split("=") for s in a.ratio))
    os.makedirs(a.out, exist_ok=True)
    out = os.path.join(a.out, a.name + ".glb")
    use = dict(ask)
    for _ in range(4):  # the warp blends regions: correct it by what the tape reads
        write(glb, out, *warp(base, use), names, parents)
        got = shared_measurements(out)
        err = {k: got[k] / (have[k] * ask[k]) for k in SHARED}
        if max(abs(e - 1) for e in err.values()) < 0.003:
            break
        use = {k: use[k] / err[k] for k in SHARED}
    old_h = desc["height_m"]
    desc.update(rig=a.name + ".glb", height_m=round(got["height"], 5))
    desc.pop("hair", None)
    with open(os.path.join(a.out, a.name + ".character.json"), "w", encoding="utf-8") as f:
        json.dump(desc, f)
    with open(os.path.join(a.out, a.name + ".measurements.json"), "w", encoding="utf-8") as f:
        json.dump(got, f, indent=2)
    print(a.name, "height", old_h, "->", got["height"], {k: round(got[k], 3) for k in SHARED[1:]},
          "worst error against the request %.2f %%" % (100 * max(abs(e - 1) for e in err.values())))


if __name__ == "__main__":
    main()
