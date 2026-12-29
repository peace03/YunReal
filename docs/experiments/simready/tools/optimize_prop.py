"""SimReady glb 한 개를 게임용 glb로 줄인다: 정점 병합 -> 삼각형 축소 -> 새 UV -> 색/노멀/ORM 베이킹 -> 재질 1개.

  blender -b --factory-startup --python-exit-code 1 -P optimize_prop.py -- <prop> <source.glb> <out_dir> [--device OPTIX|CPU]

입력은 fix_source.py가 재질을 고친 glb다. 결과(무손실 PNG)는 finish_prop.py가 LOD와 BC7/BC5를 더해 완성한다.
PROPS 표가 소품마다 다른 값의 전부다. 난수 시드는 고정이라 같은 입력은 같은 결과를 낸다.
"""
import argparse
import json
import math
import sys
import time
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

MAX_BAKE = 2048  # bakes run at twice the final size (props.py TEXTURE_PX) up to this; finish_prop.py scales them down
sys.path.insert(0, str(Path(__file__).resolve().parent))
from props import TEXTURE_PX  # noqa: E402

GLASS = ("m_trans__glass",)

# tris: LOD0 budget. Glass stays a second mesh with the source's transmission material; the bake sees what is behind it.
# bake False: keeps the tiling source materials and UVs (45 m2 of pipe would get 137 texels/m from one atlas).
# box: loose parts for which box(sorted size in m, triangles) is true become their bounding box and never collapse;
# the bake paints the detail back (vent plates with thousands of holes, thin wires that collapse to nothing).
# grid: flat wire grids modeled as one part become one box per rod.
# cull False: keeps faces deep inside (the walls of long open pipes look hidden to the 40 test rays).
# backing: puts a dark box this many meters inside those boxes in the source, so a bake ray through a hole meets something dark.
# margin: gap between UV islands as a share of the atlas (thin wires make thousands of islands).
# glass_detail: texel density factor for the small parts behind the glass (printed dial).
# drop_flat: parts without thickness (printed marks) lose geometry too.
# min_part: loose parts whose bounding diagonal is under this many meters lose geometry (they stay in the bake).
PROPS = {
    "ibc_tank": {"tris": 14000, "margin": 0.0008, "min_part": 0.02},
    "cabinet_file": {"tris": 5000, "min_part": 0.0},
    "storage_shelf": {"tris": 16000, "margin": 0.0006, "min_part": 0.02, "box": lambda size, tris: size[1] < 0.02 and size[2] > 0.3,
                      "grid": lambda size: size[0] < 0.02 and size[1] > 0.3},
    "monitor": {"tris": 4000, "min_part": 0.004},
    "pipe_bundle": {"tris": 7000, "cull": False, "min_part": 0.0, "bake": False},
    "drum_steel": {"tris": 5000, "min_part": 0.0},
    "chair": {"tris": 14000, "min_part": 0.01},
    "pressure_tank": {"tris": 14000, "glass_detail": 5.0, "drop_flat": True, "min_part": 0.006},
    "water_pump": {"tris": 9000, "min_part": 0.003},
    "hv_generator": {"tris": 8000, "min_part": 0.01, "box": lambda size, tris: tris > 100000, "backing": 0.004},
}


def select(*objs, active=None):
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = active or objs[-1]


def triangles(obj):
    obj.data.calc_loop_triangles()
    return len(obj.data.loop_triangles)


def is_glass(mat):
    return mat is not None and mat.name.startswith(GLASS)


def strip_white_vertex_colors(meshes):
    """The source COLOR_0 is always white, but joining parts with and without it fills the gap with black."""
    for o in meshes:
        while o.data.color_attributes:
            c = o.data.color_attributes[0]
            v = np.empty(len(c.data) * 4, dtype=np.float32)
            c.data.foreach_get("color", v)
            assert v.min() > 0.99, f"{o.name}: vertex colors carry data"
            o.data.color_attributes.remove(c)
    for nt in (m.node_tree for m in bpy.data.materials if m.node_tree):
        for n in [n for n in nt.nodes if n.type == "VERTEX_COLOR"]:
            for link in list(n.outputs["Color"].links):
                link.to_socket.default_value = (1.0, 1.0, 1.0, 1.0)
                nt.links.remove(link)


def import_joined(path):
    bpy.ops.import_scene.gltf(filepath=path)
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    select(*meshes, active=meshes[0])
    bpy.ops.object.make_single_user(object=True, obdata=True)
    bpy.ops.object.parent_clear(type="CLEAR_KEEP_TRANSFORM")
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    strip_white_vertex_colors(meshes)
    if len(meshes) > 1:
        bpy.ops.object.join()
    high = bpy.context.view_layer.objects.active
    for o in list(bpy.context.scene.objects):
        if o != high:
            bpy.data.objects.remove(o)
    high.name = "high"
    return high


def split_glass(high):
    """Moves the glass faces to their own object (None when there are none)."""
    slots = [i for i, m in enumerate(high.data.materials) if is_glass(m)]
    if not slots:
        return None
    idx = np.empty(len(high.data.polygons), dtype=np.int32)
    high.data.polygons.foreach_get("material_index", idx)
    mask = np.isin(idx, slots)
    if not mask.any():
        return None
    select(high)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="DESELECT")
    bpy.ops.object.mode_set(mode="OBJECT")
    high.data.polygons.foreach_set("select", mask)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.separate(type="SELECTED")
    bpy.ops.object.mode_set(mode="OBJECT")
    glass = next(o for o in bpy.context.selected_objects if o != high)
    glass.name = "glass"
    return glass


def loose_parts(low):
    """(label per vertex, low corner per label, high corner per label)"""
    n = len(low.data.vertices)
    co = np.empty(n * 3, dtype=np.float32)
    low.data.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    edges = np.empty(len(low.data.edges) * 2, dtype=np.int32)
    low.data.edges.foreach_get("vertices", edges)
    edges = edges.reshape(-1, 2)
    label = np.arange(n)
    while True:  # label propagation with pointer jumping
        m = np.minimum(label[edges[:, 0]], label[edges[:, 1]])
        new = label.copy()
        np.minimum.at(new, edges[:, 0], m)
        np.minimum.at(new, edges[:, 1], m)
        new = new[new]
        if np.array_equal(new, label):
            break
        label = new
    lo, hi = np.full((n, 3), np.inf), np.full((n, 3), -np.inf)
    np.minimum.at(lo, label, co)
    np.maximum.at(hi, label, co)
    return label, lo, hi


def delete_vertices(low, mask):
    select(low)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="DESELECT")
    bpy.ops.object.mode_set(mode="OBJECT")
    low.data.vertices.foreach_set("select", mask)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.delete(type="VERT")
    bpy.ops.object.mode_set(mode="OBJECT")


def box_mesh(name, corners):
    """One closed box per (low corner, high corner)."""
    quads = ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3))
    verts = [[(hi if c >> (2 - a) & 1 else lo)[a] for a in range(3)] for lo, hi in corners for c in range(8)]
    me = bpy.data.meshes.new(name)
    me.from_pydata(verts, [], [[8 * k + v for v in q] for k in range(len(corners)) for q in quads])
    obj = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(obj)
    return obj


def grid_rods(low, label, lo, hi, part):
    """(low corner, high corner) of the straight rods of a wire grid that was modeled as one part, found from its long edges."""
    co = np.empty(len(low.data.vertices) * 3, dtype=np.float32)
    low.data.vertices.foreach_get("co", co)
    edges = np.empty(len(low.data.edges) * 2, dtype=np.int32)
    low.data.edges.foreach_get("vertices", edges)
    edges = edges.reshape(-1, 2)
    ends = co.reshape(-1, 3)[edges[label[edges[:, 0]] == part]]
    along = np.abs(ends[:, 0] - ends[:, 1])
    size = hi[part] - lo[part]
    rods = []
    for axis in range(3):
        if size[axis] < 0.3:
            continue
        pick = ends[(along[:, axis] > 0.09) & (np.delete(along, axis, axis=1).max(axis=1) < 0.01)].reshape(-1, 3)
        across = next(a for a in np.argsort(-size) if a != axis)
        pick = pick[np.argsort(pick[:, across])]
        for rod in np.split(pick, np.flatnonzero(np.diff(pick[:, across]) > 0.012) + 1):
            if len(rod) and np.ptp(rod[:, axis]) > 0.8 * size[axis]:
                rods.append((rod.min(axis=0), rod.max(axis=0)))
    return rods


def split_boxes(low, wanted, grid=None):
    """Moves the loose parts picked by wanted(size, triangles) out of low and returns their bounding boxes as one mesh.
    Parts picked by grid(size) become one box per rod."""
    label, lo, hi = loose_parts(low)
    first = np.empty(len(low.data.polygons), dtype=np.int32)
    low.data.polygons.foreach_get("loop_start", first)
    loops = np.empty(len(low.data.loops), dtype=np.int32)
    low.data.loops.foreach_get("vertex_index", loops)
    count = np.bincount(label[loops[first]], minlength=len(label))
    picked = [i for i in np.unique(label) if wanted(np.sort(hi[i] - lo[i]), count[i])]
    assert picked, "no part matches the box rule"
    corners = [(lo[i], hi[i]) for i in picked]
    grids = [i for i in np.unique(label) if grid and grid(np.sort(hi[i] - lo[i]))]
    for i in grids:
        rods = grid_rods(low, label, lo, hi, i)
        print("GRID", lo[i].round(3), hi[i].round(3), "rods", len(rods))
        corners += rods
    boxes = box_mesh("boxes", corners)
    boxes["corners"] = [float(v) for c in corners for v in (*c[0], *c[1])]
    delete_vertices(low, np.isin(label, picked + grids))
    select(boxes)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.mesh.quads_convert_to_tris()
    bpy.ops.object.mode_set(mode="OBJECT")
    return boxes


def add_backing(high, corners, inset):
    """Dark boxes just inside the box parts of the source mesh."""
    c = np.array(corners).reshape(-1, 2, 3)
    back = box_mesh("backing", [(lo + inset, hi - inset) for lo, hi in c])
    mat = bpy.data.materials.new("backing")
    mat.use_nodes = True
    bsdf = next(n for n in mat.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
    bsdf.inputs["Base Color"].default_value = (0.012, 0.012, 0.012, 1.0)
    bsdf.inputs["Roughness"].default_value = 0.9
    back.data.materials.append(mat)
    select(back, high, active=high)
    bpy.ops.object.join()


def drop_small_parts(low, min_size, flat):
    """Removes loose parts with a bounding diagonal under min_size (screw heads, wire ends) and, with flat, parts without
    any thickness (printed marks): the bake paints both back."""
    if min_size <= 0:
        return 0
    label, lo, hi = loose_parts(low)
    small = np.linalg.norm(hi - lo, axis=1)[label] < min_size
    if flat:
        small |= (hi - lo).min(axis=1)[label] < 2e-5
    if not small.any():
        return 0
    delete_vertices(low, small)
    return int(len(np.unique(label[small])))


def collapse(low, budget):
    for _ in range(4):  # the ratio is approximate, so step toward the budget
        now = triangles(low)
        if now <= budget * 1.02:
            break
        d = low.modifiers.new("collapse", "DECIMATE")
        d.ratio = budget / now
        bpy.ops.object.modifier_apply(modifier=d.name)


def drop_hidden_faces(low, boxes=None, rays=40):
    """Removes faces no outside viewer can see: every ray from both sides of the face hits the prop again."""
    me = low.data
    verts = [v.co.copy() for v in me.vertices]
    solid, faces = list(verts), [tuple(p.vertices) for p in me.polygons]
    if boxes:
        faces += [tuple(v + len(solid) for v in p.vertices) for p in boxes.data.polygons]
        solid += [v.co.copy() for v in boxes.data.vertices]
    tree = BVHTree.FromPolygons(solid, faces, all_triangles=True)
    eps = max(low.dimensions) * 1e-4
    golden = math.pi * (3.0 - math.sqrt(5.0))
    dirs = []
    for i in range(rays):  # even directions over the sphere
        z = 1.0 - 2.0 * (i + 0.5) / rays
        r = math.sqrt(1.0 - z * z)
        dirs.append(Vector((r * math.cos(golden * i), r * math.sin(golden * i), z)))
    hidden = np.zeros(len(me.polygons), dtype=bool)
    for p in me.polygons:
        n, c = p.normal, p.center
        corners = [c] + [c.lerp(verts[v], 0.8) for v in p.vertices]
        seen = False
        for q in corners:
            for d in dirs:
                side = d.dot(n)
                if abs(side) < 0.05:
                    continue
                if tree.ray_cast(q + n * (eps if side > 0 else -eps), d)[0] is None:
                    seen = True
                    break
            if seen:
                break
        hidden[p.index] = not seen
    if hidden.any():
        select(low)
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.select_all(action="DESELECT")
        bpy.ops.object.mode_set(mode="OBJECT")
        me.polygons.foreach_set("select", hidden)
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.delete(type="FACE")
        bpy.ops.object.mode_set(mode="OBJECT")
    return int(hidden.sum())


def simplify(low, budget, min_part, cull=True, keep_uv=False, box=None, grid=None, flat=False):
    select(low)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.mesh.remove_doubles(threshold=1e-5)
    bpy.ops.object.mode_set(mode="OBJECT")
    dropped = drop_small_parts(low, min_part, flat)
    boxes = split_boxes(low, box, grid) if box else None
    if boxes:
        budget -= triangles(boxes)
        select(low)
    planar = low.modifiers.new("planar", "DECIMATE")
    planar.decimate_type = "DISSOLVE"
    planar.angle_limit = math.radians(1.0)
    if keep_uv:
        planar.delimit = {"MATERIAL", "UV"}
    bpy.ops.object.modifier_apply(modifier=planar.name)
    tri = low.modifiers.new("tri", "TRIANGULATE")
    bpy.ops.object.modifier_apply(modifier=tri.name)
    hidden = 0
    if cull:
        collapse(low, budget * 4)
        hidden = drop_hidden_faces(low, boxes)
        select(low)
    collapse(low, budget)
    if boxes:
        low["box_corners"] = list(boxes["corners"])
        select(boxes, low, active=low)
        bpy.ops.object.join()
    return dropped, hidden


def unwrap(low, margin, detail=None):
    """Smart UV; an edge is shaded hard only where the UV islands are split too, so the normal bake has no seams.
    detail: (low corner, high corner, factor); loose parts inside that box get `factor` times the texels per meter."""
    while low.data.uv_layers:
        low.data.uv_layers.remove(low.data.uv_layers[0])
    low.data.uv_layers.new(name="UVMap")
    select(low)
    if low.data.has_custom_normals:
        bpy.ops.mesh.customdata_custom_splitnormals_clear()
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.mesh.mark_sharp(clear=True)
    bpy.ops.mesh.mark_seam(clear=True)
    bpy.ops.uv.smart_project(angle_limit=math.radians(60), island_margin=0.0, area_weight=0.0)
    bpy.ops.uv.select_all(action="SELECT")
    bpy.ops.uv.average_islands_scale()
    if detail:
        bpy.ops.object.mode_set(mode="OBJECT")
        label, lo, hi = loose_parts(low)
        inside = ((lo >= detail[0]) & (hi <= detail[1])).all(axis=1)[label]
        assert inside.any(), "no part inside the detail box"
        loops = np.empty(len(low.data.loops), dtype=np.int32)
        low.data.loops.foreach_get("vertex_index", loops)
        uv = np.empty(len(loops) * 2, dtype=np.float32)
        low.data.uv_layers[0].data.foreach_get("uv", uv)
        uv = uv.reshape(-1, 2)
        uv[inside[loops]] *= detail[2]
        low.data.uv_layers[0].data.foreach_set("uv", uv.ravel())
        bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.uv.pack_islands(rotate=True, margin_method="FRACTION", margin=margin)
    bpy.ops.uv.seams_from_islands()
    bpy.ops.object.mode_set(mode="OBJECT")
    bpy.ops.object.shade_smooth()
    me = low.data
    seam = np.empty(len(me.edges), dtype=bool)
    me.edges.foreach_get("use_seam", seam)
    normals = np.empty(len(me.polygons) * 3, dtype=np.float32)
    me.polygons.foreach_get("normal", normals)
    normals = normals.reshape(-1, 3)
    loop_edge = np.empty(len(me.loops), dtype=np.int32)
    me.loops.foreach_get("edge_index", loop_edge)
    face = np.repeat(np.arange(len(me.polygons)), 3)
    order = np.argsort(loop_edge, kind="stable")
    e, f = loop_edge[order], face[order]
    sharp = np.zeros(len(me.edges), dtype=bool)
    pair = np.flatnonzero(e[1:] == e[:-1])
    cos = np.einsum("ij,ij->i", normals[f[pair]], normals[f[pair + 1]])
    sharp[e[pair]] = cos < math.cos(math.radians(35))
    me.edges.foreach_set("use_edge_sharp", sharp & seam)
    me.update()


def uv_stats(low):
    """(surface area m2, share of the UV square in use)"""
    me = low.data
    area = np.empty(len(me.polygons), dtype=np.float32)
    me.polygons.foreach_get("area", area)
    uv = np.empty(len(me.loops) * 2, dtype=np.float32)
    me.uv_layers[0].data.foreach_get("uv", uv)
    t = uv.reshape(-1, 3, 2)
    a, b = t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]
    return float(area.sum()), float(np.abs(a[:, 0] * b[:, 1] - a[:, 1] * b[:, 0]).sum() / 2)


def bake_setup(device):
    s = bpy.context.scene
    s.render.engine = "CYCLES"
    s.cycles.seed = 7
    s.cycles.use_denoising = False
    if device != "CPU":
        prefs = bpy.context.preferences.addons["cycles"].preferences
        prefs.compute_device_type = device
        prefs.refresh_devices()
        for d in prefs.devices:
            d.use = d.type == device
        s.cycles.device = "GPU"


def image(name, side, color):
    img = bpy.data.images.new(name, side, side, alpha=False, float_buffer=False, is_data=not color)
    return img


def emission_copy(source, which):
    """A copy of the material whose EMIT bake returns base color, or (1, roughness, metallic).
    The source material stays as it is."""
    mat = source.copy()
    nt = mat.node_tree
    bsdf = next((n for n in nt.nodes if n.type == "BSDF_PRINCIPLED"), None)
    out = next(n for n in nt.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output)
    emit = nt.nodes.new("ShaderNodeEmission")

    def feed(socket, target):
        if socket.links:
            nt.links.new(socket.links[0].from_socket, target)
        else:
            v = socket.default_value
            target.default_value = v if hasattr(v, "__len__") == hasattr(target.default_value, "__len__") else (v, v, v, 1.0)

    if which == "color":
        feed(bsdf.inputs["Base Color"], emit.inputs["Color"])
    else:
        comb = nt.nodes.new("ShaderNodeCombineColor")
        comb.inputs[0].default_value = 1.0
        feed(bsdf.inputs["Roughness"], comb.inputs[1])
        feed(bsdf.inputs["Metallic"], comb.inputs[2])
        nt.links.new(comb.outputs[0], emit.inputs["Color"])
    nt.links.new(emit.outputs[0], out.inputs["Surface"])
    return mat


def bake(high, low, node, img, kind, samples, extrusion):
    s = bpy.context.scene
    s.cycles.samples = samples
    node.image = img
    low.active_material.node_tree.nodes.active = node
    select(high, low, active=low)
    bpy.ops.object.bake(type=kind, use_selected_to_active=True, cage_extrusion=extrusion, max_ray_distance=extrusion * 2.0,
                        margin=8, margin_type="EXTEND", use_clear=True, normal_space="TANGENT")


def pixels(img):
    a = np.empty(img.size[0] * img.size[1] * 4, dtype=np.float32)
    img.pixels.foreach_get(a)
    return a.reshape(img.size[1], img.size[0], 4)


def final_material(name, color, normal, orm):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = next(n for n in nt.nodes if n.type == "BSDF_PRINCIPLED")

    def tex(img):
        n = nt.nodes.new("ShaderNodeTexImage")
        n.image = img
        return n

    nt.links.new(tex(color).outputs[0], bsdf.inputs["Base Color"])
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    nt.links.new(tex(orm).outputs[0], sep.inputs[0])
    nt.links.new(sep.outputs[1], bsdf.inputs["Roughness"])
    nt.links.new(sep.outputs[2], bsdf.inputs["Metallic"])
    nmap = nt.nodes.new("ShaderNodeNormalMap")
    nt.links.new(tex(normal).outputs[0], nmap.inputs["Color"])
    nt.links.new(nmap.outputs[0], bsdf.inputs["Normal"])
    # The glTF exporter reads occlusion from this node group.
    group = bpy.data.node_groups.new("glTF Material Output", "ShaderNodeTree")
    group.interface.new_socket("Occlusion", in_out="INPUT", socket_type="NodeSocketFloat")
    g = nt.nodes.new("ShaderNodeGroup")
    g.node_tree = group
    nt.links.new(sep.outputs[0], g.inputs["Occlusion"])
    return mat


def export(objs, out, prop, stats, t0):
    select(*objs, active=objs[0])
    path = out / f"{prop}.glb"
    bpy.ops.export_scene.gltf(filepath=str(path), use_selection=True, export_format="GLB", export_image_format="AUTO",
                              export_tangents=False, export_yup=True, export_animations=False,
                              export_vertex_color="NONE")
    report = {"prop": prop, "triangles": sum(triangles(o) for o in objs), **stats, "bytes": path.stat().st_size}
    (out / f"{prop}.optimize.json").write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8", newline="\n")
    print("REPORT", json.dumps(report), "seconds", round(time.time() - t0, 1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("prop", choices=sorted(PROPS))
    ap.add_argument("source")
    ap.add_argument("out")
    ap.add_argument("--device", default="CPU")
    a = ap.parse_args(sys.argv[sys.argv.index("--") + 1:])
    cfg = PROPS[a.prop]
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    t0 = time.time()

    bpy.ops.wm.read_factory_settings(use_empty=True)
    high = import_joined(a.source)
    source_tris = triangles(high)
    glass = split_glass(high)
    select(high)
    bpy.ops.object.duplicate()
    low = bpy.context.view_layer.objects.active
    low.name = a.prop
    baked = cfg.get("bake", True)
    dropped, hidden = simplify(low, cfg["tris"], cfg["min_part"], cull=cfg.get("cull", True), keep_uv=not baked,
                               box=cfg.get("box"), grid=cfg.get("grid"), flat=cfg.get("drop_flat", False))
    if not baked:
        select(low)
        bpy.ops.mesh.customdata_custom_splitnormals_clear()
        bpy.ops.object.shade_smooth_by_angle(angle=math.radians(35))
        export([low], out, a.prop, {"source_triangles": source_tris, "dropped_parts": dropped, "hidden_faces": hidden}, t0)
        return
    detail = None
    if "glass_detail" in cfg:  # what the glass covers: the gauge dial
        corners = np.array([v.co for v in glass.data.vertices])
        reach = np.ptp(corners, axis=0).max() * 0.25
        detail = (corners.min(axis=0) - reach, corners.max(axis=0) + reach, cfg["glass_detail"])
    unwrap(low, cfg.get("margin", 0.002), detail)
    area, used = uv_stats(low)
    final = TEXTURE_PX[a.prop][0]
    side = min(MAX_BAKE, final * 2)

    if "backing" in cfg:
        add_backing(high, low["box_corners"], cfg["backing"])
    bake_setup(a.device)
    low.data.materials.clear()
    target = bpy.data.materials.new("bake")
    target.use_nodes = True
    low.data.materials.append(target)
    low.data.polygons.foreach_set("material_index", np.zeros(len(low.data.polygons), dtype=np.int32))
    node = target.node_tree.nodes.new("ShaderNodeTexImage")
    diag = np.linalg.norm(np.array(low.dimensions))
    ext = float(diag) * 0.006
    color, normal, orm, ao = (image(n, side, n == "color") for n in ("color", "normal", "orm", "ao"))
    bake(high, low, node, normal, "NORMAL", 16, ext)
    bake(high, low, node, ao, "AO", 64, ext)
    sources = list(high.data.materials)
    for img, which in ((color, "color"), (orm, "orm")):
        for i, m in enumerate(sources):
            high.data.materials[i] = emission_copy(m, which)
        bake(high, low, node, img, "EMIT", 8, ext)
    hit = pixels(orm)[..., 0] > 0.5  # the EMIT bake writes 1 there wherever a ray met the source
    black = float((pixels(color)[hit][:, :3].max(axis=1) < 0.004).mean())
    p = pixels(orm)
    p[..., 0] = pixels(ao)[..., 0]
    orm.pixels.foreach_set(p.ravel())
    orm.update()

    low.data.materials.clear()
    low.data.materials.append(final_material(a.prop, color, normal, orm))
    keep = [low]
    if glass is not None:
        simplify(glass, 200, 0.0, cull=False)
        keep.append(glass)
    export(keep, out, a.prop, {"source_triangles": source_tris, "dropped_parts": dropped, "hidden_faces": hidden,
                               "surface_m2": round(area, 3), "uv_used": round(used, 3), "texture_px": final, "black_share": round(black, 4),
                               "texels_per_m": round(final * math.sqrt(used / area))}, t0)


main()
