"""구운 glb에 품질 LOD(MSFT_lod)와 BC7/BC5 DDS 텍스처를 더해 게임용 소품을 완성한다.

  python -P docs/experiments/simready/tools/finish_prop.py lods              # 엔진 mesh.optimize로 LOD 메시 생성(잠금 필요)
  python -P docs/experiments/simready/tools/finish_prop.py build [소품...]   # out/baked + out/lods -> props/<이름>.glb, .dds

텍스처: 색과 ORM은 BC7, 노멀은 BC5. 크기 상한은 props.TEXTURE_PX. 내용이 같은 텍스처는 파일 하나를 함께 쓴다.
"""
import hashlib
import io
import json
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import props as P  # noqa: E402

BAKED, LODS, TARGET = P.OUT / "baked", P.OUT / "lods", P.ROOT / "props"
CLI = P.REPO / "build/windows-msvc-release/apps/yunreal_cli/yunreal_cli.exe"
ALBEDO_FLOOR = 30  # sRGB 0-255: darkest base color of a non-metal (charcoal is about 40, fresh asphalt 50)
COMPONENTS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}
DTYPES = {5121: np.uint8, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
# max_errors: about 1 px at the runtime's switch distances. Weights under 1 drop up to 20% more triangles at the same cap.
# lock_border stays off: the pipe bundle is locked anyway (several materials) and the others only gain triangles.
LOD_OPTIONS = {"ratios": [0.5, 0.2], "max_errors": [0.01, 0.024], "normal_weight": 0.5, "uv_weight": 0.3}
# The pipe bundle is 6 m long but its pipes are 0.2 m wide: the cap follows the pipe ends, not the bundle.
LOD_EXTRA = {"pipe_bundle": {"max_errors": [0.002, 0.005]}}


class Glb:
    def __init__(self, path):
        data = Path(path).read_bytes()
        n = int.from_bytes(data[12:16], "little")
        self.json = json.loads(data[20:20 + n])
        self.bin = data[28 + n:]

    def view(self, index):
        v = self.json["bufferViews"][index]
        start = v.get("byteOffset", 0)
        return self.bin[start:start + v["byteLength"]], v.get("byteStride")

    def accessor(self, index):
        a = self.json["accessors"][index]
        data, stride = self.view(a["bufferView"])
        dtype, width = np.dtype(DTYPES[a["componentType"]]), COMPONENTS[a["type"]]
        packed = dtype.itemsize * width
        raw = np.frombuffer(data, np.uint8)[a.get("byteOffset", 0):]
        rows = np.lib.stride_tricks.as_strided(raw, (a["count"], packed), (stride or packed, 1))
        return np.ascontiguousarray(rows).view(dtype).reshape(a["count"], width)

    def image(self, texture):
        data, _ = self.view(self.json["images"][self.json["textures"][texture]["source"]]["bufferView"])
        return Image.open(io.BytesIO(data)).convert("RGB")


class Writer:
    """Packs the geometry of the final glb; textures stay outside as .dds."""

    def __init__(self):
        self.views, self.accessors, self.data = [], [], bytearray()

    def add(self, array, kind, target):
        self.data += b"\0" * (-len(self.data) % 4)
        self.views.append({"buffer": 0, "byteOffset": len(self.data), "byteLength": array.nbytes, "target": target})
        self.data += array.tobytes()
        entry = {"bufferView": len(self.views) - 1, "componentType": {np.dtype(v): k for k, v in DTYPES.items()}[array.dtype],
                 "count": len(array), "type": kind}
        if kind == "VEC3":
            entry.update(min=array.min(0).tolist(), max=array.max(0).tolist())
        self.accessors.append(entry)
        return len(self.accessors) - 1

    def primitive(self, glb, prim):
        out = {"attributes": {}, "material": prim["material"]}
        used, index = np.unique(glb.accessor(prim["indices"]).ravel(), return_inverse=True)
        for name, kind in (("POSITION", "VEC3"), ("NORMAL", "VEC3"), ("TEXCOORD_0", "VEC2")):
            if name in prim["attributes"]:
                out["attributes"][name] = self.add(glb.accessor(prim["attributes"][name])[used], kind, 34962)
        out["indices"] = self.add(index.astype(np.uint16 if len(used) < 65535 else np.uint32), "SCALAR", 34963)
        return out


def triangles(glb, mesh):
    return sum(glb.json["accessors"][p["indices"]]["count"] // 3 for p in glb.json["meshes"][mesh]["primitives"])


def lods():
    import measure
    p = measure.player("lods", P.scene("empty"))
    LODS.mkdir(parents=True, exist_ok=True)
    rows = {}
    for name in sys.argv[2:] or P.PROPS:
        r = p.call("mesh.optimize", source_path=f"out/baked/{name}.glb", quality=True, lod_glb_dir="out/lods", runs=1, **(LOD_OPTIONS | LOD_EXTRA.get(name, {})))
        rows[name] = r["quality_lods"]
        print(name, [[(v["triangles"], round(v["error_radius"], 4), round(v["measured_max"], 4)) for v in m] for m in r["quality_lods"]], flush=True)
    print("validation errors", measure.close(p))
    path = measure.RESULTS / "quality_lods.json"
    P.write_json(path, (json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}) | rows)


def floor_albedo(color, orm):
    """Raises non-metal texels whose brightest channel is under ALBEDO_FLOOR, keeping their hue. Returns (image, share of used texels)."""
    c = np.asarray(color, np.float32)
    m = np.asarray(orm.getchannel("B").resize(color.size, Image.BILINEAR))
    used = np.asarray(orm.getchannel("G").resize(color.size, Image.BILINEAR)) > 0  # roughness 0 = empty atlas
    peak = c.max(-1)
    low = (peak < ALBEDO_FLOOR) & (m < 128)
    lifted = np.where(peak[..., None] > 4, c * (ALBEDO_FLOOR / np.maximum(peak, 1))[..., None], ALBEDO_FLOOR)
    return Image.fromarray(np.where(low[..., None], lifted, c).round().astype(np.uint8)), float((low & used).sum() / max(1, used.sum()))


def dds(image, side, kind, name, cache):
    """Scales down to `side`, renormalizes normals, writes a .dds once per distinct content and returns its file name."""
    if image.width > side:
        image = image.resize((side, side), Image.BOX if image.width % side == 0 else Image.LANCZOS)
    if kind == "bc5":
        n = np.asarray(image, np.float32) / 127.5 - 1.0
        n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-6)
        image = Image.fromarray(((n + 1.0) * 127.5).round().astype(np.uint8))
    key = (hashlib.sha256(image.tobytes()).hexdigest(), kind)
    if key not in cache:
        cache[key] = f"{name}.dds"
        source = P.OUT / f"{name}.png"
        image.save(source, compress_level=1)
        subprocess.run([CLI, "texture", "compress", source, "--out", TARGET / cache[key], "--format", kind], check=True, stdout=subprocess.DEVNULL)
        source.unlink()
    return cache[key]


def build(name):
    base = Glb(BAKED / f"{name}.glb")
    levels = [Glb(LODS / f"{name}_lod{i}.glb") for i in (1, 2)]
    color_px, orm_px = P.TEXTURE_PX[name]
    w, cache, images, floors = Writer(), {}, [], {}
    materials = json.loads(json.dumps(base.json["materials"]))
    for old in TARGET.glob(f"{name}*.dds"):
        old.unlink()

    def use(slot, file):
        if file not in images:
            images.append(file)
        slot["index"] = images.index(file)

    for m in materials:
        pbr = m.get("pbrMetallicRoughness", {})
        if "baseColorTexture" not in pbr:
            continue
        stem = name if m["name"] == name else f"{name}_{m['name']}"
        orm = base.image(pbr["metallicRoughnessTexture"]["index"])
        color, floors[m["name"]] = floor_albedo(base.image(pbr["baseColorTexture"]["index"]), orm)
        normal = base.image(m["normalTexture"]["index"])
        use(pbr["baseColorTexture"], dds(color, color_px, "bc7-srgb", f"{stem}_color", cache))
        file = dds(orm, orm_px, "bc7", f"{stem}_orm", cache)
        use(pbr["metallicRoughnessTexture"], file)
        if "occlusionTexture" in m:
            use(m["occlusionTexture"], file)
        use(m["normalTexture"], dds(normal, color_px, "bc5", f"{stem}_normal", cache))

    meshes, nodes, roots, counts = [], [], [], []
    for n in base.json["nodes"]:
        if "mesh" not in n:
            continue
        assert not {"translation", "rotation", "scale", "matrix"} & n.keys(), n
        index = n["mesh"]
        node = {"name": n["name"], "mesh": len(meshes)}
        chain = [triangles(base, index)]
        meshes.append({"name": n["name"], "primitives": [w.primitive(base, p) for p in base.json["meshes"][index]["primitives"]]})
        roots.append(node)
        ids = []
        for level in levels:  # a level must save at least 10%, as in the runtime
            count = triangles(level, index)
            if chain[0] >= 500 and count <= chain[-1] * 0.9:
                ids.append(level)
                chain.append(count)
        if ids:
            node["lods"] = [(level, index) for level in ids]
        counts.append(chain + [chain[-1]] * (3 - len(chain)))
    nodes = roots[:]
    for node in roots:
        ids = []
        for i, (level, index) in enumerate(node.pop("lods", [])):
            prims = level.json["meshes"][index]["primitives"]
            for p, q in zip(prims, base.json["meshes"][index]["primitives"], strict=True):
                p["material"] = q["material"]
            meshes.append({"name": f"{node['name']}_lod{i + 1}", "primitives": [w.primitive(level, p) for p in prims]})
            nodes.append({"name": f"{node['name']}_lod{i + 1}", "mesh": len(meshes) - 1})
            ids.append(len(nodes) - 1)
        if ids:
            node["extensions"] = {"MSFT_lod": {"ids": ids}}
    used = {e for m in materials for e in m.get("extensions", {})} | {"MSFT_lod"}
    used |= {e for m in materials for s in (*m.get("pbrMetallicRoughness", {}).values(), m.get("normalTexture"), m.get("occlusionTexture"))
             if isinstance(s, dict) for e in s.get("extensions", {})}
    doc = {"asset": {"version": "2.0", "generator": "YunReal simready finish_prop.py", "copyright": "NVIDIA, CC BY 4.0, modified"},
           "extensionsUsed": sorted(used), "scene": 0, "scenes": [{"nodes": list(range(len(roots)))}], "nodes": nodes, "meshes": meshes,
           "materials": materials, "textures": [{"source": i} for i in range(len(images))], "images": [{"uri": f} for f in images],
           "accessors": w.accessors, "bufferViews": w.views, "buffers": [{"byteLength": len(w.data) + (-len(w.data) % 4)}]}
    text = json.dumps(doc, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    blob = bytes(w.data) + b"\0" * (-len(w.data) % 4)
    (TARGET / f"{name}.glb").write_bytes(b"glTF" + (2).to_bytes(4, "little") + (28 + len(text) + len(blob)).to_bytes(4, "little")
                                         + len(text).to_bytes(4, "little") + b"JSON" + text + len(blob).to_bytes(4, "little") + b"BIN\0" + blob)
    report = json.loads((BAKED / f"{name}.optimize.json").read_text(encoding="utf-8"))
    report["lod_triangles"] = [sum(c[i] for c in counts) for i in range(3)]
    report["texture_mb"] = round(sum((TARGET / f).stat().st_size for f in images) / 1e6, 1)
    report["albedo_floor_share"] = {k: round(v, 4) for k, v in floors.items()}
    report["bytes"] = sum((TARGET / f).stat().st_size for f in [f"{name}.glb", *images])
    P.write_json(TARGET / f"{name}.optimize.json", report)
    return name, report["lod_triangles"], report["texture_mb"], report["albedo_floor_share"]


if __name__ == "__main__":
    if sys.argv[1] == "lods":
        lods()
    else:
        with ThreadPoolExecutor(4) as pool:  # each job waits on the BC encoder process
            for row in pool.map(build, sys.argv[2:] or list(P.PROPS)):
                print(*row, flush=True)
