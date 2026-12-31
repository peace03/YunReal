"""Writes the folder of replacement number tables for bundle.mjs: which person, the shape layers, and what of the default person is switched off.
usage: python make_tables.py <nobody checkout> <fit .npz> <person.json> <encode_shape.mjs> <tables folder> [skin maps .npz] [shape folder] [views.json]
person.json: {"seed", "male" (1 or 0), "melanin", "blood", "oxygen", "gaze" [x, y, z] in m,
"lids" [[upper, lower] mm for the left, the right eye], "lip_gain" [blood, melanin], "skin_gain" [melanin, blood], "ear_glow", "age",
"lid_line" [darkness ln, groove mm, half width mm, darkness at the lash roots ln] of the open lid fold, "nostril" [reach, light under the nose],
"lid_tone" ln [melanin, blood] at the lid edge, "eye" [brightness, redness of the caruncle, redness, brightness of the lid margins]}
The eyes keep the base column of the original: what it adds for other ages was drawn after portraits of its own person."""
import json
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np


def patch(tables, rel, pairs):
    f = tables / f"{rel}.patch.json"
    f.parent.mkdir(parents=True, exist_ok=True)
    f.write_text(json.dumps(pairs, ensure_ascii=False, indent=1), encoding="utf-8")


def main():
    checkout, fit, person, encoder, tables = map(Path, sys.argv[1:6])
    who = json.loads(person.read_text(encoding="utf-8"))
    src = checkout / "src"
    if tables.exists():
        shutil.rmtree(tables)
    tables.mkdir(parents=True)
    d = np.load(fit)
    tmp = tables.parent / (tables.name + "_fit")
    tmp.mkdir(exist_ok=True)
    d["d1"].astype("<f8").tofile(tmp / "d1.bin")
    d["h2"].astype("<f8").tofile(tmp / "h2.bin")
    eyes = d["eyes"].round(3).tolist()
    (tmp / "eyes.json").write_text(json.dumps(eyes), encoding="utf-8")
    subprocess.run(["node", str(encoder), str(tmp), str(tables)], check=True, stdin=subprocess.DEVNULL)
    ear = (src / "kafes/kulak_tablo.ts").read_text(encoding="utf-8").split("\n")
    ear[1] = "export const KULAK: string = '';"  # the second table of this file only serves other ages
    (tables / "kafes/kulak_tablo.ts").write_text("\n".join(ear), encoding="utf-8")
    who.setdefault("melanin", 0.012), who.setdefault("blood", 0.02)
    patch(tables, "sozlesme/kisi.ts", [["tohum: 58_1967, yas: 58, erkek: 1, melanin: 0.020, kan: 0.023, oksijen: 0.75",
                                        "tohum: %d, yas: 58, erkek: %d, melanin: %.5f, kan: %.5f, oksijen: %.3f" % (who["seed"], who["male"], who["melanin"], who["blood"], who["oxygen"])]])
    # Places where the default portrait had been smoothed by hand, the nostril shift of the 58-year-old, his eye centres.
    patch(tables, "kafes/hedef.ts", [["return X[3 * v + 2] < -10 ? 0 : Math.max(0, Math.min(1, 1.6 - 1.6 * q)); }", "return 0 * q; }"],
                                     ["return k((Math.abs(X[3 * v]) - 42) / 12) *", "return 0 * k((Math.abs(X[3 * v]) - 42) / 12) *"]])
    patch(tables, "kafes/kafa.ts", [["const DELIK_AC = { mm: 1.5,", "const DELIK_AC = { mm: 0,"]])
    # How far his lids stand from the mesh at rest [upper down, lower up] in mm.
    patch(tables, "goz/kapak_oynat.ts", [["{ L: [32.4, 16.5, 74.47], R: [-31.39, 15.22, 74.7] }", "{ L: %s, R: %s }" % tuple(map(json.dumps, eyes))],
                                         ["{ L: [0.42, -0.40], R: [-0.50, -0.30] }", "{ L: %s, R: %s }" % tuple(map(json.dumps, who["lids"]))]])
    # His mesh kept 16 kinds of spring; small tetrahedra of another shape would add more than the solver has room for.
    patch(tables, "fizik/ag.ts", [["KUCUK = 0.3e-9", "KUCUK = 0"]])
    patch(tables, "goz/portre.ts", [["[0.1117, 0.0157, 1.571]", json.dumps(who["gaze"])]])
    if len(sys.argv) > 6:
        import person_skin
        person_skin.write(tables, src, who, sys.argv[6], patch)
    if len(sys.argv) > 8:
        import person_hair
        person_hair.write(tables, src, sys.argv[7], sys.argv[8], fit, patch, tables.parent / (tables.name + "_brows.png"))
    print("tables:", sum(1 for _ in tables.rglob("*.*")), "files, eyes", eyes)


if __name__ == "__main__":
    main()
