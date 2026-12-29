"""소품 질량이 말이 되는지 본다: 원본 메시의 면적·부피와 USD 재질의 밀도·두께로 껍데기 질량을 추정한다.

껍데기 질량 = 재질별 (면적 x 두께 x 밀도)의 합. 벽의 안팎 면을 모두 세므로 실제 질량은 보통 이 값의 절반쯤이다.
원본 질량 / 껍데기 질량이 RANGE 밖이면 이상치다. 보정값은 정상 소품 비율의 중앙값 x 껍데기 질량이고,
모델링된 벽 부피 x 밀도(그 값이 껍데기 질량 이하일 때만 믿는다)보다 가벼워지지 않게 한다.

  blender -b --factory-startup --python-exit-code 1 -P docs/experiments/simready/tools/mass_check.py
"""
import json
import sys
from pathlib import Path

import bmesh
import bpy
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import props as P  # noqa: E402

TABLE = json.loads((P.ROOT / "source_materials.json").read_text(encoding="utf-8"))
RANGE = (0.25, 1.5)


def measure(name):
    """(hull volume, box volume, {material: (area, signed volume)}) of the source mesh in m2 / m3."""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=str(P.OUT / "original" / f"{name}.glb"))
    parts, points = {}, []
    for o in [o for o in bpy.context.scene.objects if o.type == "MESH"]:
        me = o.data
        me.calc_loop_triangles()
        co = np.empty(len(me.vertices) * 3, dtype=np.float32)
        me.vertices.foreach_get("co", co)
        world = np.array(o.matrix_world)
        co = co.reshape(-1, 3) @ world[:3, :3].T + world[:3, 3]
        points.append(co)
        index = np.empty(len(me.loop_triangles) * 3, dtype=np.int32)
        me.loop_triangles.foreach_get("vertices", index)
        slot = np.empty(len(me.loop_triangles), dtype=np.int32)
        me.loop_triangles.foreach_get("material_index", slot)
        t = co[index].reshape(-1, 3, 3).astype(np.float64)
        cross = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        for i, m in enumerate(me.materials):
            pick = slot == i
            a, v = parts.get(m.name, (0.0, 0.0))
            parts[m.name] = (a + np.linalg.norm(cross[pick], axis=1).sum() / 2, v + np.einsum("ij,ij->", t[pick, 0], cross[pick]) / 6)
    points = np.unique(np.concatenate(points).round(4), axis=0)
    bm = bmesh.new()
    for p in points:
        bm.verts.new(p)
    hull = bmesh.ops.convex_hull(bm, input=bm.verts, use_existing_faces=False)
    bmesh.ops.delete(bm, geom=list({*hull["geom_interior"], *hull["geom_unused"]} & set(bm.verts)), context="VERTS")
    volume = bm.calc_volume()
    bm.free()
    return abs(volume), float(np.prod(np.ptp(points, axis=0))), parts


def main():
    rows = {}
    for name, (sid, _label, _mass, *_rest) in P.PROPS.items():
        hull, box, parts = measure(name)
        table = TABLE[sid]
        shell = wall = 0.0
        for material, (area, volume) in parts.items():
            r = table.get(material) or next(r for k, r in table.items() if material.startswith(k))  # the converter adds suffixes
            shell += area * r["thickness_m"] * r["density"]
            wall += abs(volume) * r["density"]
        source = P.SOURCE_MASS[name]
        rows[name] = {"source_kg": source, "hull_m3": round(hull, 4), "box_m3": round(box, 4), "area_m2": round(sum(a for a, _ in parts.values()), 2),
                      "source_over_hull_kg_m3": round(source / hull), "shell_kg": round(shell, 1), "wall_volume_kg": round(wall, 1),
                      "source_over_shell": round(source / shell, 3)}
    normal = [r["source_over_shell"] for r in rows.values() if RANGE[0] <= r["source_over_shell"] <= RANGE[1]]
    for name, r in rows.items():
        r["outlier"] = r["source_over_shell"] not in normal
        r["mass_kg"] = r["source_kg"]
        if r["outlier"]:
            wall = r["wall_volume_kg"] if r["wall_volume_kg"] <= r["shell_kg"] else 0.0
            r["mass_kg"] = float(round(max(float(np.median(normal)) * r["shell_kg"], wall)))
        assert abs(r["mass_kg"] - P.PROPS[name][2]) < 0.01, f"{name}: props.py has {P.PROPS[name][2]}, the rule gives {r['mass_kg']}"
        print("MASS", name, r)
    P.write_json(P.ROOT / "results" / "mass.json", {"range": RANGE, "median_ratio": round(float(np.median(normal)), 3), "props": rows})


main()
