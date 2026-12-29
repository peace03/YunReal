"""Mapsynth 오프라인 텍스처 시험: 스캔·생성 텍스처를 같은 장면에 올려 비교한다(헤드리스 MCP).

  python -P docs/experiments/mapsynth/tools/trial.py prep     # ORM 묶기, 메시(glb), BC7/BC5 DDS, 장면
  python -P docs/experiments/mapsynth/tools/trial.py seams    # 타일 이음새 수치
  python -P docs/experiments/mapsynth/tools/trial.py condition  # Asset Conditioner(GPU 잠금 안에서)
  python -P docs/experiments/mapsynth/tools/trial.py shots    # 캡처(GPU 잠금 안에서)
  python -P docs/experiments/mapsynth/tools/trial.py aocheck  # 스캔에서 AO를 뺀 대조군(GPU 잠금 안에서)
  python -P docs/experiments/mapsynth/tools/trial.py gpu      # 1080p GPU 시간·VRAM(GPU 잠금 안에서)
  python -P docs/experiments/mapsynth/tools/trial.py sheet    # 비교 시트

입력은 %LOCALAPPDATA%/YunReal/mapsynth_work (scan/ gen2k/ preset2k/ object/ scanobj/), 중간 파일은 out/(git 제외)에 둔다.
"""
import importlib.util
import json
import math
import os
import shutil
import statistics
import struct
import subprocess
import sys
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT.parents[2]
OUT = ROOT / "out"
TEX = OUT / "tex"
LOCAL = Path(os.environ["LOCALAPPDATA"]) / "YunReal"
WORK = LOCAL / "mapsynth_work"
SHOTS = LOCAL / "mapsynth_shots"
CLI = REPO / "build/windows-msvc-release/apps/yunreal_cli/yunreal_cli.exe"

spec = importlib.util.spec_from_file_location("capture", REPO / "docs/experiments/interactive_water/tools/capture.py")
capture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(capture)
capture.OUT = OUT

# material -> (Poly Haven id, label, tile size in metres: scan, gen, preset)
MATS = {
    "bark": ("bark_willow", "나무껍질 bark", (1.0, 1.0, 1.0)),
    "rock_face": ("rock_face_04", "바위 rock_face", (2.0, 2.0, 2.0)),
    "forest_floor": ("forrest_ground_01", "숲 바닥 forest_floor", (2.0, 2.0, 2.0)),
    "mud_leaves": ("brown_mud_leaves_01", "진흙·잎 mud_leaves", (1.3, 2.0, 1.3)),
}
SIDES = {"scan": "Poly Haven 스캔", "gen": "Mapsynth gen", "preset": "Mapsynth preset"}
SRC = {"scan": ("scan", "jpg"), "gen": ("gen2k", "png"), "preset": ("preset2k", "png")}
STATION = {name: 60.0 * i for i, name in enumerate(MATS)}  # x of each station, far enough apart not to share light


def load(side, mat, kind, mode="RGB"):
    folder, ext = SRC[side]
    return Image.open(WORK / folder / f"{MATS[mat][0]}_{kind}_2k.{ext}").convert(mode)


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")


# --- meshes ------------------------------------------------------------------------------------

def tangents(pos, nrm, uv, tri):
    """Per-vertex glTF tangents; w is chosen so that the bitangent points to the top of the image (OpenGL maps)."""
    e1, e2 = pos[tri[:, 1]] - pos[tri[:, 0]], pos[tri[:, 2]] - pos[tri[:, 0]]
    d1, d2 = uv[tri[:, 1]] - uv[tri[:, 0]], uv[tri[:, 2]] - uv[tri[:, 0]]
    det = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
    det = np.where(np.abs(det) < 1e-12, 1e-12, det)[:, None]
    t = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) / det
    up = -(e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) / det
    ts, bs = np.zeros_like(pos), np.zeros_like(pos)
    for k in range(3):
        np.add.at(ts, tri[:, k], t)
        np.add.at(bs, tri[:, k], up)
    ts -= nrm * (ts * nrm).sum(1, keepdims=True)
    ts /= np.maximum(np.linalg.norm(ts, axis=1, keepdims=True), 1e-9)
    w = np.where((np.cross(nrm, ts) * bs).sum(1) < 0, -1.0, 1.0)
    return np.concatenate([ts, w[:, None]], 1)


def write_glb(path, pos, nrm, uv, tri):
    pos, nrm, uv = (np.asarray(a, np.float32) for a in (pos, nrm, uv))
    tri = np.asarray(tri, np.uint32)
    tan = tangents(pos, nrm, uv, tri).astype(np.float32)
    blobs = [a.tobytes() for a in (pos, nrm, tan, uv, tri)]
    views, at = [], 0
    for i, b in enumerate(blobs):
        views.append({"buffer": 0, "byteOffset": at, "byteLength": len(b), "target": 34963 if i == 4 else 34962})
        at += len(b)
    n = len(pos)
    accessors = [{"bufferView": 0, "componentType": 5126, "count": n, "type": "VEC3", "min": pos.min(0).tolist(), "max": pos.max(0).tolist()},
                 {"bufferView": 1, "componentType": 5126, "count": n, "type": "VEC3"},
                 {"bufferView": 2, "componentType": 5126, "count": n, "type": "VEC4"},
                 {"bufferView": 3, "componentType": 5126, "count": n, "type": "VEC2"},
                 {"bufferView": 4, "componentType": 5125, "count": tri.size, "type": "SCALAR"}]
    doc = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}], "materials": [{}],
           "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TANGENT": 2, "TEXCOORD_0": 3}, "indices": 4, "material": 0}]}],
           "buffers": [{"byteLength": at}], "bufferViews": views, "accessors": accessors}
    js = json.dumps(doc).encode()
    js += b" " * (-len(js) % 4)
    data = b"".join(blobs)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(struct.pack("<III", 0x46546C67, 2, 28 + len(js) + len(data)) + struct.pack("<II", len(js), 0x4E4F534A) + js
                     + struct.pack("<II", len(data), 0x004E4942) + data)
    return tan


def plane(path, w, h, vertical):
    """A flat w x h metre patch, UV in metres."""
    x, y = np.meshgrid(np.linspace(-w / 2, w / 2, 17), np.linspace(0, h, 17) if vertical else np.linspace(h / 2, -h / 2, 17))
    x, y = x.ravel(), y.ravel()
    z = np.zeros_like(x)
    pos = np.stack([x, y, z], 1) if vertical else np.stack([x, z, -y], 1)
    nrm = np.tile([0, 0, 1.0] if vertical else [0, 1.0, 0], (len(x), 1))
    write_glb(path, pos, nrm, np.stack([x, -y], 1), grid_tris(17, 17, pos, nrm))


def grid_tris(cols, rows, pos, nrm):
    i = np.arange((rows - 1) * cols).reshape(rows - 1, cols)[:, :-1].ravel()
    tri = np.concatenate([np.stack([i, i + 1, i + cols], 1), np.stack([i + 1, i + cols + 1, i + cols], 1)])
    face = np.cross(pos[tri[0, 1]] - pos[tri[0, 0]], pos[tri[0, 2]] - pos[tri[0, 0]])
    return tri if face @ nrm[tri[0, 0]] > 0 else tri[:, ::-1]


def trunk(path, radius, height):
    """A cylinder, UV in metres along the girth (a whole number of 1 m tiles) and the height."""
    a, y = np.meshgrid(np.linspace(0, 2 * math.pi, 97), np.linspace(0, height, 33))
    a, y = a.ravel(), y.ravel()
    nrm = np.stack([np.sin(a), np.zeros_like(a), np.cos(a)], 1)
    pos = nrm * radius + np.stack([np.zeros_like(a), y, np.zeros_like(a)], 1)
    write_glb(path, pos, nrm, np.stack([a / (2 * math.pi) * round(2 * math.pi * radius), -y], 1), grid_tris(97, 33, pos, nrm))


def read_obj(path):
    rows = {"v": [], "vt": [], "vn": [], "f": []}
    for line in path.read_text().splitlines():
        k, *v = line.split()
        if k == "f":
            rows["f"].append([int(p.split("/")[0]) - 1 for p in v])
        elif k in rows:
            rows[k].append([float(x) for x in v])
    uv = np.array(rows["vt"])
    uv[:, 1] = 1 - uv[:, 1]
    return np.array(rows["v"]), np.array(rows["vn"]), uv, np.array(rows["f"])


def tangent_normal(os_png, pos, nrm, uv, tri, tan):
    """Object-space normal map -> tangent-space, with the same interpolated frame the shader uses."""
    m = np.asarray(Image.open(os_png).convert("RGB"), np.float32) / 127.5 - 1
    n = m.shape[0]
    out = np.zeros((n, n, 3), np.float32)
    out[..., 2] = 1
    p = uv * n - 0.5
    for t in tri:
        a, b, c = p[t]
        x0, y0 = np.floor(np.minimum(np.minimum(a, b), c)).astype(int) - 1
        x1, y1 = np.ceil(np.maximum(np.maximum(a, b), c)).astype(int) + 2
        x, y = np.meshgrid(np.arange(max(x0, 0), min(x1, n)), np.arange(max(y0, 0), min(y1, n)))
        d = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
        if abs(d) < 1e-9 or not x.size:
            continue
        wb = ((x - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (y - a[1])) / d
        wc = ((b[0] - a[0]) * (y - a[1]) - (x - a[0]) * (b[1] - a[1])) / d
        ok = (wb > -0.6) & (wc > -0.6) & (wb + wc < 1.6)
        if not ok.any():
            continue
        wb, wc, x, y = wb[ok, None], wc[ok, None], x[ok], y[ok]
        mix = lambda v: v[t[0]] * (1 - wb - wc) + v[t[1]] * wb + v[t[2]] * wc  # noqa: E731
        nn = mix(nrm)
        nn /= np.linalg.norm(nn, axis=1, keepdims=True)
        tt = mix(tan[:, :3])
        bb = np.cross(nn, tt) * tan[t[0], 3]
        s = m[y, x]
        out[y, x] = np.stack([(s * tt).sum(1), (s * bb).sum(1), (s * nn).sum(1)], 1)
    out /= np.maximum(np.linalg.norm(out, axis=2, keepdims=True), 1e-6)
    return Image.fromarray(((out * 0.5 + 0.5) * 255 + 0.5).clip(0, 255).astype(np.uint8))


# --- textures and scenes -----------------------------------------------------------------------

def bake_object(obj, file):
    src = WORK / "object" / obj
    pos, nrm, uv, tri = read_obj(src / f"{obj}.obj")
    tan = write_glb(OUT / file, pos, nrm, uv, tri)
    return tangent_normal(src / f"{obj}_normal_os.png", pos, nrm, uv, tri, tan)


def compress(png, fmt):
    out = png.with_suffix(".dds")
    subprocess.run([str(CLI), "texture", "compress", str(png), "--out", str(out), "--format", fmt], check=True, capture_output=True)
    return out.stat().st_size


def orm(rough, ao=None):
    g = rough.convert("L")
    return Image.merge("RGB", (ao or Image.new("L", g.size, 255), g, Image.new("L", g.size, 0)))


def material(name, tile_m=0.0):
    tex = lambda kind, space: {"path": f"tex/{name}_{kind}.dds", "color_space": space}  # noqa: E731
    doc = {"version": "1.0", "shader": "pbr_deferred",
           "textures": {"albedo": tex("color", "srgb"), "normal": tex("normal", "linear"), "metallic_roughness": tex("orm", "linear"),
                        "occlusion": tex("orm", "linear")},
           "scalars": {"metallic": 0.0, "roughness": 1.0}, "vectors": {"base_color": [1, 1, 1, 1]}}
    if tile_m:
        doc["uv_transform"] = {"offset": [0, 0], "scale": [1 / tile_m, 1 / tile_m], "rotation": 0}
    write_json(OUT / f"{name}.yun.mat.json", doc)


def entity(eid, **components):
    return {"id": eid, "components": components}


def pose(position, rotation=(0, 0, 0), scale=(1, 1, 1)):
    return {"position": list(position), "rotation_euler_deg": list(rotation), "scale": list(scale)}


def mesh(eid, file, mat, position, yaw=0.0, scale=1.0):
    r = {"mesh": file}
    if mat:
        r["material"] = f"{mat}.yun.mat.json"
    return entity(eid, Transform=pose(position, (0, yaw, 0), (scale,) * 3), MeshRenderer=r)


def camera(eid, position, target, fov, primary=False):
    d = [t - p for t, p in zip(target, position)]
    yaw = math.degrees(math.atan2(-d[0], -d[2]))
    pitch = math.degrees(math.atan2(d[1], math.hypot(d[0], d[2])))
    return entity(eid, Transform=pose(position, (pitch, yaw, 0)), Camera={"fov_deg": fov, "near_plane": 0.02, "far_plane": 300, "primary": primary})


LIGHT = [entity("sun", Transform=pose((0, 0, 0), (-38, 40, 0)),
                DirectionalLight={"color": [1, 0.95, 0.88], "intensity_lux": 60000, "cast_shadows": True, "shadow_max_distance": 40}),
         entity("sky", SkyAtmosphere={"dynamic_sky": True, "sun_intensity": 20},
                PostProcessVolume={"taa_enabled": True, "bloom_intensity": 0.03, "auto_exposure_enabled": False, "exposure_ev": 0.0, "tonemap_look": 1})]
VIEWS = {"near": "근접", "mid": "중거리", "tile": "타일 반복"}


def save_scene(name, entities):
    write_json(OUT / f"{name}.yun.scene.json", {"version": "1.0", "settings": {"fixed_dt": 1 / 60, "seed": 7, "gravity": [0, -9.81, 0]}, "entities": LIGHT + entities})


def material_scene(side):
    e = []
    for name, x in STATION.items():
        mat = f"{side}_{name}"
        if name in ("forest_floor", "mud_leaves"):
            e += [mesh(f"{name}_patch", "floor.glb", mat, (x, 0, 0)),
                  camera(f"{name}_near", (x + 0.1, 0.75, 1.0), (x, 0, 0.35), 50),
                  camera(f"{name}_mid", (x, 1.65, 4.5), (x, 0, 0.5), 55),
                  camera(f"{name}_tile", (x, 9.0, 14.0), (x, 0, 0), 55)]
        elif name == "rock_face":
            e += [mesh(f"{name}_patch", "wall.glb", mat, (x, 0, 0)), mesh(f"{name}_base", "floor.glb", f"{side}_forest_floor", (x, 0, 0)),
                  camera(f"{name}_near", (x + 0.3, 1.5, 1.0), (x, 1.4, 0), 50),
                  camera(f"{name}_mid", (x + 1.5, 1.65, 4.5), (x, 1.8, 0), 55),
                  camera(f"{name}_tile", (x, 6.0, 14.0), (x, 5.5, 0), 55)]
        else:
            e += [mesh(f"{name}_base", "floor.glb", f"{side}_forest_floor", (x, 0, 0))]
            e += [mesh(f"{name}_{i}", "trunk.glb", mat, (x + dx, 0, dz), yaw) for i, (dx, dz, yaw) in enumerate(((0, 0, 0), (-1.8, -1.5, 80), (1.9, -2.2, 200), (0.7, -4.5, 120)))]
            e += [camera(f"{name}_near", (x + 0.1, 1.45, 0.95), (x, 1.4, 0), 50),
                  camera(f"{name}_mid", (x + 0.3, 1.65, 4.0), (x, 1.6, -0.5), 55),
                  camera(f"{name}_tile", (x, 3.5, 9.5), (x, 3.6, 0), 55)]
    e[[i for i, c in enumerate(e) if c["id"] == "forest_floor_mid"][0]]["components"]["Camera"]["primary"] = True
    save_scene(side, e)


OBJECTS = {"boulder_plain": ("바위: 풍화 전", (0, 0, 0)), "boulder_weathered": ("바위: 이끼·풍화 베이크", (4, 0, 0)), "boulder_scan": ("바위: 스캔 boulder_01", (8, 0, 0)),
           "trunk_plain": ("줄기: 풍화 전", (12, 0, 0)), "trunk_weathered": ("줄기: 이끼·풍화 베이크", (16, 0, 0)), "trunk_scan": ("줄기: 스캔 dead_tree_trunk", (20, 0, 0)),
           "moss_scan": ("이끼 바위: 스캔 rock_moss_set_01", (26, 0, 0))}


def gltf_bounds(path):
    doc = json.loads(path.read_text(encoding="utf-8"))
    acc = [doc["accessors"][p["attributes"]["POSITION"]] for m in doc["meshes"] for p in m["primitives"]]
    return np.min([a["min"] for a in acc], 0), np.max([a["max"] for a in acc], 0)


def object_scene():
    """The same camera offset and fov per family; the moss comes from the mossy side of the bake (north, away from the sun)."""
    files = {"boulder_plain": ("boulder.glb", "boulder_plain"), "boulder_weathered": ("boulder.glb", "boulder_weathered"),
             "boulder_scan": ("scanobj/boulder_01/boulder_01_2k.gltf", ""), "trunk_plain": ("trunk_atlas.glb", "trunk_plain"),
             "trunk_weathered": ("trunk_atlas.glb", "trunk_weathered"), "trunk_scan": ("scanobj/dead_tree_trunk/dead_tree_trunk_2k.gltf", ""),
             "moss_scan": ("scanobj/rock_moss_set_01/rock_moss_set_01_2k.gltf", "")}
    e = [mesh("base", "floor.glb", "scan_forest_floor", (13, 0, 0), scale=1.6)]
    for name, (_, at) in OBJECTS.items():
        file, mat = files[name]
        e.append(mesh(name, file, mat, at))
        if name.startswith("trunk") and name != "trunk_scan":
            far, near, fov = ((1.9, 1.3, 2.6), 0.9), ((0.45, 0.7, 0.75), 0.45), 50
        else:
            far, near, fov = ((1.7, 1.3, 2.6), 0.45), ((0.75, 1.0, 1.25), 0.45), 50
        for view, (off, h) in (("mid", far), ("near", near)):
            for tag, sign in (("", 1), ("_back", -1)):
                e.append(camera(f"{name}_{view}{tag}", (at[0] + sign * off[0], off[1], sign * off[2]), (at[0], h, 0), fov))
    e[-1]["components"]["Camera"]["primary"] = True
    save_scene("objects", e)


def prep():
    TEX.mkdir(parents=True, exist_ok=True)
    plane(OUT / "floor.glb", 30, 30, False)
    plane(OUT / "wall.glb", 24, 12, True)
    trunk(OUT / "trunk.glb", 1 / math.pi, 8)
    shutil.copytree(WORK / "scanobj", OUT / "scanobj", dirs_exist_ok=True)
    jobs = []

    def put(name, color, normal, packed):
        for kind, img, fmt in (("color", color, "bc7-srgb"), ("normal", normal, "bc5"), ("orm", packed, "bc7")):
            path = TEX / f"{name}_{kind}.png"
            img.save(path, compress_level=1)
            jobs.append((path, fmt))

    for side in SIDES:
        for name, (_, _, tile) in MATS.items():
            packed = load(side, name, "arm") if side == "scan" else orm(load(side, name, "rough", "L"))
            if side == "scan":  # ground, bark and rock hold no metal
                packed = Image.merge("RGB", (*packed.split()[:2], Image.new("L", packed.size, 0)))
            put(f"{side}_{name}", load(side, name, "diff"), load(side, name, "nor_gl"), packed)
            material(f"{side}_{name}", tile[list(SIDES).index(side)])
        material_scene(side)
    with ProcessPoolExecutor(2) as pool:
        normals = list(pool.map(bake_object, ("boulder", "trunk"), ("boulder.glb", "trunk_atlas.glb")))
    for obj, normal in zip(("boulder", "trunk"), normals):
        src = WORK / "object" / obj
        ao = Image.open(src / f"{obj}_vis.png").getchannel("A")
        packed = orm(Image.open(src / f"{obj}_rough.png"), ao)
        for state, color in (("plain", f"{obj}_plain_albedo.png"), ("weathered", f"{obj}_albedo.png")):
            put(f"{obj}_{state}", Image.open(src / color).convert("RGB"), normal, packed)
            material(f"{obj}_{state}")
    object_scene()
    with ThreadPoolExecutor(6) as pool:
        sizes = dict(zip([j[0].stem for j in jobs], pool.map(lambda j: compress(*j), jobs)))
    source = {}
    for side in SIDES:
        folder, ext = SRC[side]
        kinds = ("diff", "nor_gl", "arm") if side == "scan" else ("diff", "nor_gl", "rough")
        for name, (sid, *_) in MATS.items():
            source[f"{side}_{name}"] = sum((WORK / folder / f"{sid}_{k}_2k.{ext}").stat().st_size for k in kinds)
    write_json(ROOT / "results/sizes.json", {"source_bytes_3maps": source, "dds_bytes": sizes})
    print(source, sizes)


def seam_row(key):
    side, name = key
    r = {}
    for kind in ("diff", "nor_gl", "rough", "disp"):
        a = np.asarray(load(side, name, kind, "I" if kind == "disp" else "RGB"), np.float32)
        a = a.reshape(a.shape[0], a.shape[1], -1)
        edge, inner = 0.0, 0.0
        for axis in (0, 1):
            step = np.abs(np.roll(a, -1, axis) - a).mean(axis=(1 - axis, 2))
            mid = np.median(step[:-1])
            edge, inner = max(edge, float(step[-1] / mid)), max(inner, float(np.percentile(step[:-1], 99) / mid))
        r[kind], r[f"{kind}_inner_p99"] = round(edge, 2), round(inner, 2)
    lum = np.asarray(load(side, name, "diff").convert("L").resize((16, 16), Image.BOX), np.float32)
    r["blotch_std_16x16"] = round(float(lum.std()), 2)  # large light and dark areas make the repeat visible
    return r


def seams():
    """Step across the tile edge / median step between neighbouring rows inside (worst axis). Below or near the
    99th percentile of the inner steps: the edge does not stand out."""
    keys = [(s, m) for s in SIDES for m in MATS]
    with ThreadPoolExecutor(4) as pool:
        rows = dict(zip(("_".join(k) for k in keys), pool.map(seam_row, keys)))
    write_json(ROOT / "results/seams.json", rows)
    for k, r in rows.items():
        print(k, r)


def player(tag, scene, **kw):
    return capture.Player(capture_rel(OUT / f"{scene}.yun.scene.json"), tag, size=(1920, 1080), **kw)


def capture_rel(path):
    return str(path.relative_to(REPO)).replace("\\", "/")


def shoot(side):
    p = player(f"shot_{side}", side)
    p.call("scene.prewarm", frames=2)
    if side == "objects":
        cams = [f"{n}_{v}{t}" for n in OBJECTS for v in ("mid", "near") for t in ("", "_back")]
    else:
        cams = [f"{m}_{v}" for m in MATS for v in VIEWS]
    raw = OUT / "raw" / side
    folder = SHOTS / side
    folder.mkdir(parents=True, exist_ok=True)
    for cam in cams:
        p.call("render.capture_aov", width=1280, height=960, aovs=["lit"], frames=32, camera_entity=cam, output_dir=capture_rel(raw))
        max(raw.glob("*.png"), key=lambda f: f.stat().st_mtime).replace(folder / f"{cam}.png")
    errors = p.close()
    log = p.log_path.read_text(encoding="utf-8", errors="replace")
    warn = sorted({line[:200] for line in log.splitlines() if "warn" in line.lower() or "placeholder" in line})
    return {"validation_errors": errors, "warnings": warn[:8]}


def condition():
    """Asset Conditioner on the two baked objects: units, pivot, hulls, LODs, provenance."""
    p = player("condition", "objects")
    rows = {}
    for name, file in (("boulder", "boulder.glb"), ("trunk", "trunk_atlas.glb")):
        r = p.call("asset.condition", source_path=file, dest_dir="conditioned", name=name, pivot="origin", motion="static",
                   collider="decompose", max_hulls=4, auto_lod=True,
                   license={"spdx": "self-generated", "author": "YunReal (Mapsynth offline CLI output)", "source_url": "https://github.com/xirtus/Mapsynth", "title": name})
        rows[name] = {k: r[k] for k in ("triangles", "lods", "collider_shape", "hull_count", "fit_ratio", "size_m", "warnings") if k in r}
    print("validation errors", p.close(), json.dumps(rows, ensure_ascii=False))
    write_json(ROOT / "results/condition.json", rows)


def aocheck():
    """Is the look difference only the missing AO map? Scans with AO = 1 against the shipped scans and gen."""
    scene = json.loads((OUT / "scan.yun.scene.json").read_text(encoding="utf-8"))
    for name in MATS:
        ao = load("scan", name, "arm")
        print(name, "scan AO mean", round(float(np.asarray(ao.getchannel("R"), np.float32).mean() / 255), 3))
        orm(load("scan", name, "rough", "L")).save(TEX / f"noao_{name}_orm.png")
        compress(TEX / f"noao_{name}_orm.png", "bc7")
        doc = json.loads((OUT / f"scan_{name}.yun.mat.json").read_text(encoding="utf-8"))
        for slot in ("metallic_roughness", "occlusion"):
            doc["textures"][slot]["path"] = f"tex/noao_{name}_orm.dds"
        write_json(OUT / f"noao_{name}.yun.mat.json", doc)
    for e in scene["entities"]:
        if "MeshRenderer" in e["components"]:
            r = e["components"]["MeshRenderer"]
            r["material"] = r["material"].replace("scan_", "noao_")
    write_json(OUT / "noao.yun.scene.json", scene)
    print(shoot("noao"))
    names = {"scan": SIDES["scan"], "noao": "스캔, AO 없음", "gen": SIDES["gen"]}
    grid("sheet_ao_check.jpg", [[(SHOTS / s / f"{m}_near.png", f"{MATS[m][1]} · {t}") for s, t in names.items()] for m in MATS])


def shots():
    tags = sys.argv[2:] or [*SIDES, "objects"]
    with ThreadPoolExecutor(2) as pool:
        for tag, r in zip(tags, pool.map(shoot, tags)):
            print(tag, r, flush=True)


def gpu():
    """1080p, primary camera (forest_floor_mid), sides alternated."""
    rows = {}
    for _ in range(3):
        for side in ("scan", "gen"):
            p = player(f"gpu_{side}", side, validation=False)
            p.call("scene.prewarm", frames=2)
            rows.setdefault(side, []).append(p.call("render.profile_frame", frames=120, warmup_frames=300))
            p.close()
    keys = ("total_gpu_ms", "p50_ms", "p99_ms", "material_texture_bytes", "vram_usage_mb")
    out = {s: {k: [round(r[k], 3) for r in runs] for k in keys} | {"gpu_ms_median": round(statistics.median(r["total_gpu_ms"] for r in runs), 3)} for s, runs in rows.items()}
    write_json(ROOT / "results/gpu.json", out)
    print(json.dumps(out, indent=1))


def label(img, xy, text, size=22):
    d = ImageDraw.Draw(img)
    font = ImageFont.truetype("malgun.ttf", size)
    b = d.textbbox((xy[0] + 8, xy[1] + 4), text, font=font)
    d.rectangle((xy[0], xy[1], b[2] + 8, b[3] + 6), fill="black")
    d.text((xy[0] + 8, xy[1] + 4), text, fill="white", font=font)


def grid(file, rows, w=640, h=480):
    """rows: lists of (path, caption)."""
    out = Image.new("RGB", (max(map(len, rows)) * (w + 6) - 6, len(rows) * (h + 6) - 6), "white")
    for y, row in enumerate(rows):
        for x, (path, text) in enumerate(row):
            at = (x * (w + 6), y * (h + 6))
            out.paste(Image.open(path).convert("RGB").resize((w, h), Image.LANCZOS), at)
            label(out, at, text)
    (ROOT / "shots").mkdir(exist_ok=True)
    for folder in (SHOTS, ROOT / "shots"):
        out.save(folder / file, quality=85)
    print(SHOTS / file, out.size)


def sheet():
    for name, (_, text, _) in MATS.items():
        grid(f"sheet_{name}.jpg", [[(SHOTS / s / f"{name}_{v}.png", f"{text} · {SIDES[s]} · {VIEWS[v]}") for s in SIDES] for v in VIEWS])
    cell = lambda n, v: (SHOTS / "objects" / f"{n}_{v}.png", OBJECTS[n][0])  # noqa: E731
    boulders = ("boulder_plain", "boulder_weathered", "moss_scan")
    trunks = ("trunk_plain", "trunk_weathered", "trunk_scan")
    grid("sheet_moss_weathering.jpg", [[cell(n, v) for n in names] for names in (boulders, trunks) for v in ("mid_back", "near_back")])


if __name__ == "__main__":
    {"prep": prep, "seams": seams, "condition": condition, "shots": shots, "aocheck": aocheck, "gpu": gpu, "sheet": sheet}[sys.argv[1]]()
