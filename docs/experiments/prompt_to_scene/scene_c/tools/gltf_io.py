# Minimal glTF 2.0 read (numpy accessors) and GLB write for path C asset processing.
import json
import os
import struct

import numpy as np

_DT = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
_NC = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


class Gltf:
    def __init__(self, path):
        self.path = path
        self.dir = os.path.dirname(path)
        with open(path, encoding="utf-8") as fh:
            self.j = json.load(fh)
        self._bufs = {}

    def _buffer(self, i):
        if i not in self._bufs:
            uri = self.j["buffers"][i]["uri"]
            self._bufs[i] = np.memmap(os.path.join(self.dir, uri), dtype=np.uint8, mode="r")
        return self._bufs[i]

    def accessor(self, i):
        a = self.j["accessors"][i]
        bv = self.j["bufferViews"][a["bufferView"]]
        dt = np.dtype(_DT[a["componentType"]])
        nc = _NC[a["type"]]
        off = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
        stride = bv.get("byteStride", 0) or dt.itemsize * nc
        buf = self._buffer(bv["buffer"])
        n = a["count"]
        raw = np.lib.stride_tricks.as_strided(
            buf[off:].view(np.uint8), shape=(n, nc * dt.itemsize), strides=(stride, 1))
        out = np.ascontiguousarray(raw).view(dt).reshape(n, nc)
        if a.get("normalized") and dt != np.float32:
            out = out.astype(np.float32) / np.iinfo(dt).max
        return out if nc > 1 else out[:, 0]

    def primitive(self, p):
        at = p["attributes"]
        d = {"pos": self.accessor(at["POSITION"]).astype(np.float32),
             "nrm": self.accessor(at["NORMAL"]).astype(np.float32) if "NORMAL" in at else None,
             "uv": self.accessor(at["TEXCOORD_0"]).astype(np.float32) if "TEXCOORD_0" in at else None,
             "idx": self.accessor(p["indices"]).astype(np.uint32),
             "material": p.get("material")}
        return d


def compute_tangents(pos, nrm, uv, idx):
    """Per-vertex tangents (xyz, w = handedness) from UV gradients (Lengyel)."""
    tri = idx.reshape(-1, 3)
    p0, p1, p2 = pos[tri[:, 0]], pos[tri[:, 1]], pos[tri[:, 2]]
    w0, w1, w2 = uv[tri[:, 0]], uv[tri[:, 1]], uv[tri[:, 2]]
    e1, e2 = p1 - p0, p2 - p0
    d1, d2 = w1 - w0, w2 - w0
    r = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
    r = np.where(np.abs(r) < 1e-12, 1e-12, r)
    sdir = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) / r[:, None]
    tdir = (e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) / r[:, None]
    t = np.zeros_like(pos)
    b = np.zeros_like(pos)
    for k in range(3):
        np.add.at(t, tri[:, k], sdir)
        np.add.at(b, tri[:, k], tdir)
    t = t - nrm * np.sum(nrm * t, 1, keepdims=True)
    ln = np.linalg.norm(t, axis=1, keepdims=True)
    fallback = np.cross(nrm, np.array([0.0, 1.0, 0.0], np.float32))
    fallback = np.where(np.linalg.norm(fallback, axis=1, keepdims=True) < 1e-4,
                        np.cross(nrm, np.array([1.0, 0.0, 0.0], np.float32)), fallback)
    t = np.where(ln > 1e-8, t / np.maximum(ln, 1e-8), fallback / np.linalg.norm(fallback, axis=1, keepdims=True))
    w = np.where(np.sum(np.cross(nrm, t) * b, 1) < 0.0, -1.0, 1.0).astype(np.float32)
    return np.concatenate([t.astype(np.float32), w[:, None]], 1)


def write_glb(path, prims, materials, images):
    """prims: list of dict(pos, nrm, tan, uv, col(uint8 RGBA, optional), idx, material).
    materials: glTF material dicts whose texture fields use {"image": i}; images: list of URIs."""
    blob = bytearray()
    views, accs = [], []

    def add(arr, target, comp, typ, minmax=False):
        arr = np.ascontiguousarray(arr)
        while len(blob) % 4:
            blob.append(0)
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": arr.nbytes, "target": target})
        blob.extend(arr.tobytes())
        acc = {"bufferView": len(views) - 1, "componentType": comp, "count": int(arr.shape[0]), "type": typ}
        if comp == 5121:
            acc["normalized"] = True
        if minmax:
            acc["min"] = arr.min(0).tolist()
            acc["max"] = arr.max(0).tolist()
        accs.append(acc)
        return len(accs) - 1

    gl_prims = []
    for p in prims:
        at = {"POSITION": add(p["pos"].astype(np.float32), 34962, 5126, "VEC3", True),
              "NORMAL": add(p["nrm"].astype(np.float32), 34962, 5126, "VEC3"),
              "TANGENT": add(p["tan"].astype(np.float32), 34962, 5126, "VEC4"),
              "TEXCOORD_0": add(p["uv"].astype(np.float32), 34962, 5126, "VEC2")}
        if p.get("col") is not None:
            at["COLOR_0"] = add(p["col"].astype(np.uint8), 34962, 5121, "VEC4")
        gl_prims.append({"attributes": at, "indices": add(p["idx"].astype(np.uint32), 34963, 5125, "SCALAR"),
                         "material": p["material"]})
    textures = [{"sampler": 0, "source": i} for i in range(len(images))]
    j = {"asset": {"version": "2.0", "generator": "yunreal prompt_to_scene path C"},
         "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": os.path.basename(path)}],
         "meshes": [{"primitives": gl_prims}], "materials": materials,
         "images": [{"uri": u} for u in images], "textures": textures,
         "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
         "buffers": [{"byteLength": len(blob)}], "bufferViews": views, "accessors": accs}
    js = json.dumps(j, separators=(",", ":")).encode("utf-8")
    js += b" " * ((4 - len(js) % 4) % 4)
    while len(blob) % 4:
        blob.append(0)
    with open(path, "wb") as fh:
        fh.write(struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(blob)))
        fh.write(struct.pack("<II", len(js), 0x4E4F534A))
        fh.write(js)
        fh.write(struct.pack("<II", len(blob), 0x004E4942))
        fh.write(bytes(blob))
