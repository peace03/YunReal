"""변환본 glb가 잃어버린 재질 값을 NVIDIA USD 원본 값으로 되돌린다. 메시와 텍스처는 그대로 둔다.

  python -I docs/experiments/simready/tools/fix_source.py extract <usda_dir> <source_materials.json>   # USD -> 근거 표
  python -I docs/experiments/simready/tools/fix_source.py apply <source_materials.json> <SimReady id> <in.glb> <out.glb>

원인 1. 유리: USD 재질은 OmniGlass(굴절률·서리 거칠기)인데 변환기는 대체용 UsdPreviewSurface만 읽어 불투명 재질로 저장했다.
원인 2. 드럼: ORM 텍스처가 없는 OmniPBR 재질에서 metallic/roughness를 빼먹어 glTF 기본값(metallic 1, roughness 1)이 적용됐다.
"""
import json
import re
import struct
import sys
from pathlib import Path

OMNI_PBR_DEFAULTS = {"metallic": 0.0, "roughness": 0.5}  # OmniPBR.mdl parameter defaults


def parse_usda(text):
    """Material name -> physics attributes and shader inputs."""
    out = {}
    for block in re.split(r"\n    def Material ", text)[1:]:
        shaders = {}
        for part in re.split(r"\n        def Shader ", block)[1:]:
            shaders[re.match(r'"([^"]+)"', part)[1]] = dict(re.findall(r"inputs:(\w+(?:\.connect)?) = ([^\n]+)", part))
        physics = {k: v.strip('"') for k, v in re.findall(r"custom \w+ pxr:usd:physics_(\w+) = (.+)", block)}
        out[re.match(r'"([^"]+)"', block)[1]] = (physics, shaders)
    return out


def extract(folder, target):
    table = {}
    for path in sorted(Path(folder).glob("*.materials.usda")):
        rows = {}
        for name, (physics, shaders) in parse_usda(path.read_text(encoding="utf-8")).items():
            row = {"density": float(physics["density"]), "fill_ratio": float(physics["fillRatio"]),
                   "thickness_m": float(physics["thickness"]), "type": physics["type"]}
            glass = next((s for s in shaders.values() if "glass_ior" in s), None)
            if glass:
                color = [float(v) for v in glass["glass_color"].strip("()").split(",")]
                row["glass"] = {"color": color, "ior": float(glass["glass_ior"]), "roughness": float(glass["frosting_roughness"])}
            rows[name] = row
        table[path.name.split(".")[0]] = rows
    Path(target).write_text(json.dumps(table, indent=1) + "\n", encoding="utf-8", newline="\n")


def apply(table, prop, source, target):
    rows = json.loads(Path(table).read_text(encoding="utf-8"))[prop]
    data = Path(source).read_bytes()
    n = struct.unpack("<I", data[12:16])[0]
    j, rest = json.loads(data[20:20 + n]), data[20 + n:]
    changes = []
    for m in j["materials"]:
        pbr = m.setdefault("pbrMetallicRoughness", {})
        glass = rows.get(m["name"], {}).get("glass")
        if glass:
            m["pbrMetallicRoughness"] = {"baseColorFactor": [*glass["color"], 1.0], "metallicFactor": 0.0, "roughnessFactor": glass["roughness"]}
            m.setdefault("extensions", {}).update(KHR_materials_transmission={"transmissionFactor": 1.0}, KHR_materials_ior={"ior": glass["ior"]})
            j["extensionsUsed"] = sorted({*j.get("extensionsUsed", []), "KHR_materials_transmission", "KHR_materials_ior"})
            changes.append(f"{m['name']}: glass")
        elif not {"metallicFactor", "roughnessFactor", "metallicRoughnessTexture"} & pbr.keys():
            pbr.update(metallicFactor=OMNI_PBR_DEFAULTS["metallic"], roughnessFactor=OMNI_PBR_DEFAULTS["roughness"])
            changes.append(f"{m['name']}: OmniPBR defaults")
    text = json.dumps(j, separators=(",", ":"), ensure_ascii=False).encode()
    text += b" " * (-len(text) % 4)
    Path(target).parent.mkdir(parents=True, exist_ok=True)
    Path(target).write_bytes(b"glTF" + struct.pack("<II", 2, 20 + len(text) + len(rest)) + struct.pack("<I", len(text)) + b"JSON" + text + rest)
    print(prop, changes or "unchanged")


if __name__ == "__main__":
    {"extract": extract, "apply": apply}[sys.argv[1]](*sys.argv[2:])
