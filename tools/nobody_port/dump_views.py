"""Writes the camera of every captured demo view (cap/views/<name>_14.bin + _560.bin) as the JSON that
`yunreal_cli portrait-review --views` reads."""
import json
import struct
import sys
from pathlib import Path

NAMES = {"front": "front", "45": "deg45", "side": "side", "eye": "eye_1to1", "skin": "skin_1to1", "hair": "hair_1to1", "beard": "beard_1to1"}


def main() -> None:
    folder, out = Path(sys.argv[1]), Path(sys.argv[2])
    views = []
    for source, name in NAMES.items():
        s = struct.unpack("<760f", (folder / f"{source}_14.bin").read_bytes()[:3040])
        pose = struct.unpack("<16f", (folder / f"{source}_560.bin").read_bytes()[:64])
        # Layout: struct SceneConstants in engine/render/portrait/src/portrait_optics.hpp
        views.append({"name": name, "eye": s[32:35], "forward": s[44:47], "tan_half_fov": s[39], "focus_distance": s[752],
                      "aperture": s[753], "exposure": s[50], "backdrop": s[51] * s[50], "head_pose": pose})
    out.write_text(json.dumps(views, indent=1) + "\n", encoding="utf-8", newline="\n")
    for v in views:
        print(v["name"], [round(x, 4) for x in (*v["eye"], *v["forward"], v["tan_half_fov"], v["focus_distance"], v["aperture"], v["exposure"], v["backdrop"])])


main()
