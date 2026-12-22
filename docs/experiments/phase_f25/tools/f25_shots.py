"""Item 225 visual evidence and default-off checks (skyline42_f2a_face, FaceCam, 1080p):

- blink: eyeBlink 0.5 / 1 on the baseline player (76c2656) vs this build;
- morph + soft tissue: expression with soft_tissue "face" while the character walks and stops (the baseline keeps
  the face neutral), with the face stage alone as the reference and a |diff| x8 tile;
- lipsync: the same instants played from the v2.3, v3.0 and fallback clips of f25_lipsync.py;
- pixel identity: no facial call, and soft tissue without a facial call, baseline vs this build;
  facial.set then clear vs never.

    python -P docs/experiments/phase_f25/tools/f25_shots.py --base-exe <76c2656 yunreal_player.exe>

Captures: docs/experiments/phase_f25/out/cap (ignored), sheets: shots/ and %LOCALAPPDATA%/YunReal/phase_f2b_shots.
"""

import argparse
import json
import os
import shutil
import sys
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from PIL import Image, ImageChops, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_d1a", "tools"))
from mcp_session import NEW_EXE, REPO, Session  # noqa: E402

F25 = os.path.join(REPO, "docs", "experiments", "phase_f25")
CAP = "docs/experiments/phase_f25/out/cap"
SHOTS = os.path.join(F25, "shots")
COPY = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_f2b_shots")
SCENE = "samples/skyline42/skyline42_f2a_face.yun.scene.json"
LIPS = os.path.join(F25, "out", "lipsync")
FACE, EYES, MOUTH = (530, 60, 1390, 1080), (700, 240, 1220, 460), (760, 520, 1160, 860)
STEPS = 4
BLINK = lambda b: {"eyeBlinkLeft": b, "eyeBlinkRight": b}  # noqa: E731


def grab(s, name):
    s.call("render.capture_aov", width=1920, height=1080, aovs=["lit"], frames=24, output_dir=f"{CAP}/{name}", camera_entity="FaceCam")
    d = os.path.join(REPO, CAP, name)
    return os.path.join(d, next(f for f in sorted(os.listdir(d)) if f.endswith(".png")))


def session(exe, tag):
    s = Session(SCENE, exe=exe, log=os.path.join(F25, "out", f"shots_{tag}.log"))
    s.call("character.drive", lod="full")
    s.call("render.profile_frame", frames=1, warmup_frames=0)
    return s


def tile(img, text, scale=1.0):
    img = img.resize((int(img.size[0] * scale), int(img.size[1] * scale)), Image.LANCZOS)
    d = ImageDraw.Draw(img)
    d.rectangle((0, 0, 7 * len(text) + 10, 18), fill=(0, 0, 0))
    d.text((5, 3), text, fill=(255, 255, 255))
    return img


def crop(path, box):
    return Image.open(path).convert("RGB").crop(box)


def sheet(tiles, cols, name):
    w, h = tiles[0].size
    out = Image.new("RGB", (w * cols, h * ((len(tiles) + cols - 1) // cols)))
    for i, t in enumerate(tiles):
        out.paste(t, ((i % cols) * w, (i // cols) * h))
    path = os.path.join(SHOTS, name + ".jpg")
    out.save(path, quality=92)
    shutil.copy2(path, os.path.join(COPY, name + ".jpg"))


def diff_px(a, b):
    x, y = (np.asarray(Image.open(p).convert("RGB")) for p in (a, b))
    return int(np.any(x != y, axis=2).sum())


def shake(s, soft=True):
    """Steps towards the camera and stops: gait bob and braking swing the cheeks. One rendered frame
    per simulation step (the solver runs on skinned frames); the time then stays paused, so a capture
    keeps the last offsets. Returns the largest node offset of each step in mm."""
    s.call("character.drive", path=[[0.0, 0.0, 0.3]], loop=False, speed_mps=1.4)
    out = []
    for _ in range(STEPS):
        s.call("sim.step", steps=1)
        s.call("render.profile_frame", frames=1, warmup_frames=0)
        if soft:
            out.append(round(1000 * max(r["max_offset_m"] for r in s.call("character.status")["list"][0]["soft"]), 2))
    return out


def looks(exe, tag, new):
    """Blink stages, then the expression with soft tissue."""
    out = {}
    s = session(exe, tag)
    try:
        out["neutral"] = grab(s, tag + "_neutral")
        for b in (0.5, 1.0):
            s.call("facial.set", weights=BLINK(b), fade_in_s=0.0)
            out[f"blink{b:g}"] = grab(s, f"{tag}_blink{int(b * 100)}")
        if new:
            s.call("facial.set", weights=BLINK(1.0), fade_in_s=0.0, shading=False)
            out["blink1_noshade"] = grab(s, tag + "_blink100_noshade")
            s.call("facial.set", weights=BLINK(1.0), fade_in_s=0.0, shading=True)
        s.call("facial.set", clear=True)
    finally:
        s.close()
    for soft in ("", "face"):
        s = session(exe, tag + "_soft" + soft)
        try:
            s.call("facial.set", weights={"mouthSmileLeft": 0.9, "mouthSmileRight": 0.9, "jawOpen": 0.35}, fade_in_s=0.0)
            s.call("character.drive", soft_tissue=soft)
            out["swing_mm" + soft] = shake(s, bool(soft))
            out["joy" + soft] = grab(s, f"{tag}_joy_{soft or 'nosoft'}")
            out["status" + soft] = {"facial": s.call("facial.status")["list"][0], "character": s.call("character.status")["list"][0].get("soft")}
        finally:
            s.close()
    return out


def lipsync(exe):
    out = []
    s = session(exe, "lip")
    try:
        for line in ("l1_neutral", "l2_joy", "l3_fear"):
            spans = json.load(open(os.path.join(LIPS, line + ".spans.json"), encoding="utf-8"))
            mid = lambda x: 0.5 * (x["start_s"] + x["end_s"])  # noqa: E731
            pp = next(x for x in spans if x["viseme"] == "PP")
            vowel = max((x for x in spans if x["viseme"] in ("aa", "O", "E", "I", "U")), key=lambda x: x["end_s"] - x["start_s"])
            for what, x in (("bilabial", pp), ("vowel", vowel)):
                for kind in ("v23", "v30", "fallback"):
                    s.call("facial.play", clip=os.path.join(LIPS, f"{line}.{kind}.yfacial.json"), layer="speech", start_s=mid(x), speed=0.0, fade_in_s=0.0)
                    out.append((grab(s, f"lip_{line}_{what}_{kind}"), f"{line} {what} t={mid(x):.2f}s {kind}"))
    finally:
        s.close()
    return out


def off_pair(exe, tag):
    """No facial call at all: plain skin, then soft tissue alone in motion."""
    s = session(exe, tag + "_off")
    try:
        a = grab(s, tag + "_off_plain")
        s.call("character.drive", soft_tissue="all")
        shake(s)
        return a, grab(s, tag + "_off_soft")
    finally:
        s.close()


def clear_run(exe, joy):
    s = session(exe, f"clear{int(joy)}")
    try:
        if joy:
            s.call("facial.set", emotion="joy", fade_in_s=0.0)
        grab(s, f"clear{int(joy)}_1")
        if joy:
            s.call("facial.set", clear=True)
        return grab(s, f"clear{int(joy)}_2")
    finally:
        s.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base-exe", required=True)
    base = ap.parse_args().base_exe
    for d in (SHOTS, COPY, os.path.join(F25, "results"), os.path.join(F25, "out")):
        os.makedirs(d, exist_ok=True)
    with ThreadPoolExecutor(3) as ex:  # separate player processes
        jobs = {"base": ex.submit(looks, base, "base", False), "new": ex.submit(looks, NEW_EXE, "new", True), "lip": ex.submit(lipsync, NEW_EXE),
                "off_base": ex.submit(off_pair, base, "base"), "off_new": ex.submit(off_pair, NEW_EXE, "new"),
                "never": ex.submit(clear_run, NEW_EXE, False), "cleared": ex.submit(clear_run, NEW_EXE, True)}
        r = {k: j.result() for k, j in jobs.items()}
    b, n = r["base"], r["new"]
    sheet([tile(crop(p[k], EYES), t, 1.5) for k, a, c in (("neutral", "facial off", "facial off"), ("blink0.5", "eyeBlink 0.5", "eyeBlink 0.5"),
                                                         ("blink1", "eyeBlink 1", "eyeBlink 1"))
           for p, t in ((b, "BEFORE (F2-a) " + a), (n, "AFTER (F2.5) " + c))], 2, "f25_blink_before_after")
    sheet([tile(crop(b["blink1"], EYES), "F2-a: old lid shape, rest normals"),
           tile(crop(n["blink1_noshade"], EYES), "new lid shape, shading off"),
           tile(crop(n["blink1"], EYES), "+ morphed normals, creases, contact AO"),
           tile(ImageChops.difference(crop(n["blink1_noshade"], EYES), crop(n["blink1"], EYES)).point(lambda v: min(255, v * 8)), "|shading on - off| x8")],
          2, "f25_blink_steps")
    sheet([tile(crop(b["joyface"], FACE), "BEFORE: soft tissue on -> morph blocked", 0.7),
           tile(crop(n["joyface"], FACE), "AFTER: morph + soft tissue, walking", 0.7),
           tile(crop(n["joy"], FACE), "AFTER: morph only (same instant)", 0.7),
           tile(ImageChops.difference(crop(n["joyface"], FACE), crop(n["joy"], FACE)).point(lambda v: min(255, v * 8)), "|soft - no soft| x8", 0.7)],
          4, "f25_morph_soft")
    sheet([tile(crop(p, MOUTH), t) for p, t in r["lip"]], 6, "f25_lipsync_v23_v30_fallback")
    res = {"facial_off_vs_base_px": diff_px(r["off_base"][0], r["off_new"][0]), "soft_only_vs_base_px": diff_px(r["off_base"][1], r["off_new"][1]),
           "soft_only_moves_px": diff_px(r["off_new"][0], r["off_new"][1]), "set_clear_vs_never_px": diff_px(r["never"], r["cleared"]),
           "swing_mm": n["swing_mmface"], "base_status_soft": b["statusface"], "new_status_soft": n["statusface"]}
    with open(os.path.join(F25, "results", "shots.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(res, f, indent=1)
    print(json.dumps(res)[:2500])


if __name__ == "__main__":
    main()
