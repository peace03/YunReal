"""소품 표와 시험 장면 생성기. optimize_prop.py의 PROPS와 이름이 같다.

  python -P docs/experiments/simready/tools/props.py            # props_test 장면, ASSET_CREDITS.md, 크레딧 문자열
"""
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT.parents[2]
OUT = ROOT / "out"  # git ignored: originals, variants, logs
DATASET = "https://huggingface.co/datasets/nvidia/simready-assets"
GLB_COPY = "https://huggingface.co/datasets/codepawl/simready-glb"
GLB_COMMIT = "d529a9403ea062d57b3c0c5d7c01473b0db0beef"
LICENSE_URL = "https://creativecommons.org/licenses/by/4.0/"

# name -> SimReady id, Korean label, mass in kg (sum of the source bodies; mass_check.py corrects outliers), position, yaw, max V-HACD hulls (0 = one box)
PROPS = {
    "storage_shelf": ("storage_shelf_basic_c01", "창고 선반", 80.0, (-4.3, 0, -2.0), -90, 16),
    "cabinet_file": ("cabinet_file_a01", "파일 캐비닛", 152.14, (-2.5, 0, -2.0), -90, 0),
    "ibc_tank": ("ibcTank_a02", "IBC 탱크", 180.55, (-1.0, 0, -2.0), -90, 8),
    "hv_generator": ("Xray_machine_HVgenerator_a01", "고전압 발생기", 213.0, (0.5, 0, -2.0), -90, 0),
    "drum_steel": ("drum_steel_a01", "강철 드럼", 102.3, (1.6, 0, -2.0), -90, 8),
    "chair": ("chair_hospital_a01", "의자", 51.66, (1.5, 0, -0.5), -60, 16),
    "monitor": ("monitor_c01", "모니터", 3.78, (2.6, 0.8, -1.9), -90, 8),
    "pressure_tank": ("equipment_paintPressurePot_tank_a01", "압력 탱크", 55.21, (3.2, 0.8, -1.9), -90, 8),
    "water_pump": ("engineComponent_water_pump_a01", "워터 펌프", 1.0, (3.7, 0.8, -1.8), -90, 8),
    "pipe_bundle": ("pipe_plastic_gray_b08", "파이프 묶음", 328.0, (5.0, 0, -2.0), 0, 8),
}
SOURCE_MASS = {name: row[2] for name, row in PROPS.items()} | {"hv_generator": 16.06, "pipe_bundle": 3669.05}
# final texture side: prop -> (base color and normal, ORM). Larger props and fine hole patterns get more; the tiling pipe
# keeps its source color and normal size. BC7/BC5 costs a quarter of RGBA8 at the same size.
TEXTURE_PX = {"storage_shelf": (2048, 1024), "ibc_tank": (2048, 1024), "hv_generator": (1024, 1024), "cabinet_file": (1024, 1024),
              "chair": (1024, 1024), "drum_steel": (1024, 512), "monitor": (1024, 512), "pressure_tank": (1024, 512),
              "water_pump": (512, 512), "pipe_bundle": (1024, 512)}
# framing: prop -> (bounding radius m, center height m)
FRAME = {"storage_shelf": (1.45, 1.12), "cabinet_file": (1.1, 1.0), "ibc_tank": (0.95, 0.6), "hv_generator": (0.72, 0.47),
         "drum_steel": (0.6, 0.43), "chair": (0.82, 0.66), "monitor": (0.24, 0.19), "pressure_tank": (0.38, 0.25),
         "water_pump": (0.1, 0.055), "pipe_bundle": (3.0, 0.34)}

# id, position, target, fov: the pressure gauge and the open pipe ends
DETAIL_CAMERAS = [("cam_gauge", (3.05, 1.3, -1.45), (3.133, 1.243, -1.817), 14),
                  ("cam_pipe_end", (4.6, 0.9, 2.4), (5.0, 0.33, 0.95), 40)]


def entity(eid, **components):
    return {"id": eid, "components": components}


def pose(position, rotation=(0, 0, 0), scale=(1, 1, 1)):
    return {"position": list(position), "rotation_euler_deg": list(rotation), "scale": list(scale)}


def box(eid, position, size, material):
    return entity(eid, Transform=pose(position, scale=size), MeshRenderer={"mesh": "procedural://cube", "material": material},
                  RigidBody={"motion_type": "static"}, Collider={"shape": "box", "half_extents": [v / 2 for v in size]})  # physics ignores the Transform scale on boxes


def camera(eid, position, target, fov, primary=False):
    d = [t - p for t, p in zip(target, position)]
    yaw = math.degrees(math.atan2(-d[0], -d[2]))
    pitch = math.degrees(math.atan2(d[1], math.hypot(d[0], d[2])))
    return entity(eid, Transform=pose(position, (pitch, yaw, 0)),
                  Camera={"fov_deg": fov, "near_plane": 0.02, "far_plane": 100, "primary": primary})


def scene(kind="optimized", lod=None, lift=0.0):
    """kind: optimized | before (commit 6d02a7e) | original (materials fixed) | converter (as downloaded) | empty.
    lod: 1 or 2 forces that level at any distance."""
    entities = [
        camera("cam", (0.6, 1.9, 4.6), (0.4, 0.8, -2.0), 55, True),
        entity("sun", Transform=pose((0, 0, 0), (-48, 28, 0)),
               DirectionalLight={"color": [1, 0.95, 0.88], "intensity_lux": 60000, "cast_shadows": True, "shadow_max_distance": 30}),
        entity("sky", SkyAtmosphere={"dynamic_sky": True, "sun_intensity": 20},
               PostProcessVolume={"taa_enabled": True, "bloom_intensity": 0.03, "auto_exposure_enabled": False, "exposure_ev": 0.0,
                                  "tonemap_look": 1}),
        box("floor", (0, -0.1, -1), (16, 0.2, 14), "materials/floor.yun.mat.json"),
        box("wall", (0, 1.6, -6.2), (16, 3.2, 0.2), "materials/wall.yun.mat.json"),
        box("table", (3.15, 0.4, -1.9), (1.7, 0.8, 0.8), "materials/table.yun.mat.json"),
    ]
    for eid, position, target, fov in DETAIL_CAMERAS:
        entities.append(camera(eid, position, target, fov))
    for name, (_, _, mass, pos, yaw, _) in PROPS.items():
        r, h = FRAME[name]
        c = (pos[0], pos[1] + h, pos[2])
        k = 2.9 * r
        entities.append(camera(f"cam_{name}", (c[0] - 0.35 * k, c[1] + 0.38 * k, c[2] + 0.86 * k), c, 45))
        for tag, radii in (("lod1", 10), ("lod2", 25)):  # the runtime's switch distances, framed 1.2 radii to each side
            d = [radii * r * v for v in (-0.35, 0.38, 0.86)]
            entities.append(camera(f"far_{tag}_{name}", (c[0] + d[0], c[1] + d[1], c[2] + d[2]), c, 2 * math.degrees(math.atan(1.2 / radii))))
        if kind == "empty":
            continue
        mesh = f"props/{name}.glb" if kind == "optimized" else f"out/{kind}/{name}.glb"
        renderer = {"mesh": mesh}
        if lod:
            renderer.update(lod1_distance=0.001, lod2_distance=0.001 if lod == 2 else 1000.0)
        parts = {"Transform": pose((pos[0], pos[1] + lift, pos[2]), (0, yaw, 0)), "MeshRenderer": renderer}
        snippet = ROOT / "props" / f"{name}.entity.json"
        if kind == "optimized" and snippet.exists():
            got = json.loads(snippet.read_text(encoding="utf-8"))["components"]
            parts["RigidBody"] = got["RigidBody"]
            parts["Collider"] = got["Collider"]
            offset = got["Transform"]["position"]
            assert max(abs(v) for v in offset) < 0.05, (name, offset)
        entities.append({"id": name, "components": parts})
    return {"version": "1.0", "settings": {"fixed_dt": 1 / 60, "seed": 7, "gravity": [0, -9.81, 0]}, "entities": entities}


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=1, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")


def credits():
    lines = ["# 에셋 크레딧", "",
             "이 목록의 3D 모델은 NVIDIA SimReady Assets이며 CC BY 4.0으로 배포됩니다. 게임에 넣으면 크레딧 화면에도 같은 내용을 표시해야 합니다"
             "(`credits.text` 문자열, 예: `docs/experiments/simready/play.strings.json`). 다른 CC-BY 소스는 쓰지 않습니다.", "",
             f"- 저작자: NVIDIA ([SimReady Assets]({DATASET}))",
             f"- 라이선스: [CC BY 4.0]({LICENSE_URL})",
             f"- 받은 파일: [codepawl/simready-glb]({GLB_COPY}) 커밋 `{GLB_COMMIT}`의 USD→GLB 변환본(CodePawl)",
             "- 수정함: 삼각형 축소, 숨은 면·작은 부품 제거, UV 재작성, 색·노멀·거칠기·금속성·AO 베이킹, 재질 병합, 유리·드럼 재질 값 복원(NVIDIA USD 기준), LOD 추가, BC7/BC5 압축, 충돌체 제작", "",
             "| 파일 | 이름 | 저작자 | 원본 | 라이선스 | 수정 |", "| :--- | :--- | :--- | :--- | :--- | :--- |"]
    for name, (sid, label, *_) in PROPS.items():
        lines.append(f"| `docs/experiments/simready/props/{name}.glb`, `{name}*.dds` | {sid} ({label}) | NVIDIA | [원본]({DATASET}/tree/main/{sid}) "
                     f"| [CC BY 4.0]({LICENSE_URL}) | 수정함 |")
    (REPO / "ASSET_CREDITS.md").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")

    ids = "\n".join(", ".join(sid for sid, *_ in list(PROPS.values())[i:i + 2]) for i in range(0, len(PROPS), 2))
    text = {
        "ko": ("3D 소품: SimReady Assets, 저작자 NVIDIA", "라이선스: CC BY 4.0", "GLB 변환: CodePawl", "수정함: 메시 축소, 텍스처 베이킹, 충돌체 추가"),
        "en": ("3D props: SimReady Assets by NVIDIA", "License: CC BY 4.0", "GLB conversion: CodePawl", "Modified: reduced meshes, baked textures, added colliders"),
        "ja": ("3D小物: SimReady Assets、作者 NVIDIA", "ライセンス: CC BY 4.0", "GLB変換: CodePawl", "変更あり: メッシュ削減、テクスチャのベイク、衝突形状の追加"),
        "de": ("3D-Requisiten: SimReady Assets von NVIDIA", "Lizenz: CC BY 4.0", "GLB-Konvertierung: CodePawl", "Bearbeitet: Netze reduziert, Texturen gebacken, Kollision ergänzt"),
    }
    write_json(ROOT / "play.strings.json", {"fallback": "en", "locales": {
        loc: {"credits.text": f"{a}\n{DATASET}\n{b} ({LICENSE_URL})\n{c}\n{d}\n\n{ids}"} for loc, (a, b, c, d) in text.items()}})


def materials():
    for name, color, rough, metal in (("floor", (0.30, 0.31, 0.32), 0.7, 0.0), ("wall", (0.52, 0.53, 0.52), 0.85, 0.0),
                                      ("table", (0.22, 0.24, 0.26), 0.5, 0.0)):
        write_json(ROOT / f"materials/{name}.yun.mat.json", {"version": "1.0", "shader": "pbr_forward", "alpha_mode": "opaque",
                   "scalars": {"metallic": metal, "roughness": rough}, "vectors": {"base_color": [*color, 1.0]}})


if __name__ == "__main__":
    materials()
    write_json(ROOT / "props_test.yun.scene.json", scene())
    credits()
