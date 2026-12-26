"""Phase J-3: the sample outfit on bodies it was not made for, as it is and refitted (headless engine captures).
   python -P refit_shots.py --exe player.exe --bodies dir --refit dir --out dir [--names petite,tall,heavy]
<bodies>/<name>.character.json comes from body_variant.py, <refit>_<name>/*.garment.json from garment_refit.py."""
import argparse
import json
import os
import sys
import threading
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "phase_i1b", "tools"))
import i1b  # noqa: E402  (Mcp client, staged cameras)

GARMENTS = ("pants", "tshirt")
lock, serial = threading.Lock(), iter(range(1000))


def one(a, name, refit):
    home = os.path.dirname(i1b.SCENE)
    character = os.path.join(a.bodies, name + ".character.json") if name != "base" else "characters/skyline_android.character.json"
    worn = [os.path.join(f"{a.refit}_{name}", g + ".garment.json").replace("\\", "/") if refit else f"garments/{g}.garment.json" for g in GARMENTS]
    with open(i1b.SCENE, encoding="utf-8") as f:
        doc = json.load(f)
    for e in doc["entities"]:
        if "SkinnedCharacter" in e["components"]:
            e["components"]["SkinnedCharacter"]["character"] = character.replace("\\", "/")
    with lock:
        n = next(serial)
    src = os.path.join(home, f"j3_refit{os.getpid()}_{n}.yun.scene.json")
    with open(src, "w", encoding="utf-8") as f:
        json.dump(doc, f)
    scene, cams = "", a.cams.split(",")
    try:
        scene = i1b.staged(src, cams, [a.at], ",".join(worn))
        m = i1b.Mcp(os.path.abspath(a.exe), scene, a.width, a.height, False)
        for _ in range(a.at + 1):
            m.frame()
        st = m.call("character.status")
        c = st["list"][0]
        for cam in cams:
            m.shot(os.path.join(a.out, f"refit_{name}_{'refit' if refit else 'original'}_{cam[3:].lower()}.png"), f"{cam}_{a.at}")
        print(name, "refit" if refit else "original", "skipped", st["skipped"], st["skip_error"], "resets", c["garment_resets"], flush=True)
        m.close()
    finally:
        for f in (src, scene):
            if f and os.path.exists(f):
                os.remove(f)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--bodies", required=True)
    ap.add_argument("--refit", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--names", default="petite,tall,heavy")
    ap.add_argument("--cams", default="CamFront,CamBack")
    ap.add_argument("--at", type=int, default=100)
    ap.add_argument("--width", type=int, default=720)
    ap.add_argument("--height", type=int, default=1080)
    args = ap.parse_args()
    args.bodies, args.refit = os.path.abspath(args.bodies), os.path.abspath(args.refit)
    os.makedirs(args.out, exist_ok=True)
    with ThreadPoolExecutor(2) as pool:
        for f in [pool.submit(one, args, n, r) for n in args.names.split(",") for r in (False, True)]:
            f.result()
