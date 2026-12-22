"""Item 221 visual evidence: the D1-a android face (samples/skyline42/skyline42_f2a_face.yun.scene.json,
FaceCam) neutral vs emotion poses, visemes and lipsync frames (A2F bake vs fallback, held with
speed 0), plus the default-off checks (no facial call / after facial.set clear vs the baseline
player: pixel-identical). PNG captures land in docs/experiments/phase_f2a/out/cap, committed JPEG
sheets in shots/ and a copy of every shot in %LOCALAPPDATA%/YunReal/phase_f2_shots.

    python -P docs/experiments/phase_f2a/tools/capture_shots.py [--base-exe <baseline yunreal_player.exe>]
"""

import argparse
import json
import os
import shutil
import sys

import numpy as np
from PIL import Image, ImageChops, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_d1a", "tools"))
from mcp_session import REPO, Session  # noqa: E402

F2A = os.path.join(REPO, "docs", "experiments", "phase_f2a")
CAP_REL = "docs/experiments/phase_f2a/out/cap"
SHOTS = os.path.join(F2A, "shots")
COPY = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_f2_shots")
SCENE = "samples/skyline42/skyline42_f2a_face.yun.scene.json"
LIPS = os.path.join(F2A, "out", "lipsync")
CROP = (560, 120, 1360, 1020)  # face box of the 1920x1080 FaceCam frame


def grab(s, name, cam="FaceCam"):
    out = f"{CAP_REL}/{name}"
    s.call("render.capture_aov", width=1920, height=1080, aovs=["lit"], frames=24, output_dir=out, camera_entity=cam)
    src = os.path.join(REPO, out)
    return os.path.join(src, next(f for f in sorted(os.listdir(src)) if f.endswith(".png")))


def save(img, name, quality=90):
    out = os.path.join(SHOTS, f"{name}.jpg")
    img.convert("RGB").save(out, quality=quality)
    shutil.copy2(out, os.path.join(COPY, f"{name}.jpg"))
    print(out, flush=True)


def label(img, text):
    d = ImageDraw.Draw(img)
    d.rectangle((0, 0, 8 * len(text) + 12, 22), fill=(0, 0, 0))
    d.text((6, 5), text, fill=(255, 255, 255))
    return img


def sheet(paths_labels, name, cols=4, scale=0.5):
    tiles = [label(Image.open(p).convert("RGB").crop(CROP).resize((int((CROP[2] - CROP[0]) * scale), int((CROP[3] - CROP[1]) * scale))), t)
             for p, t in paths_labels]
    w, h = tiles[0].size
    rows = (len(tiles) + cols - 1) // cols
    out = Image.new("RGB", (w * cols, h * rows), (255, 255, 255))
    for i, t in enumerate(tiles):
        out.paste(t, ((i % cols) * w, (i // cols) * h))
    save(out, name)


def diff_pixels(a, b) -> int:
    x, y = np.asarray(Image.open(a).convert("RGB")), np.asarray(Image.open(b).convert("RGB"))
    return int(np.any(x != y, axis=2).sum())


def clear_check() -> int:
    """Two fresh sessions, same calls except B poses the face (joy) for one capture and clears it:
    the next capture must equal A's (consecutive captures of one session differ by temporal state,
    so the comparison is between sessions at the same point)."""
    caps = []
    for tag, joy in [("a", False), ("b", True)]:
        s = Session(SCENE, log=os.path.join(F2A, "out", f"clear_{tag}.log"))
        try:
            s.call("character.drive", lod="full")
            s.call("render.profile_frame", frames=1, warmup_frames=0)
            if joy:
                s.call("facial.set", emotion="joy", fade_in_s=0.0)
            grab(s, f"clear_{tag}_1")
            if joy:
                s.call("facial.set", clear=True)
            caps.append(grab(s, f"clear_{tag}_2"))
        finally:
            s.close()
    return diff_pixels(caps[0], caps[1])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base-exe", default=os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "f2a_tmp", "base_player",
                                                       "yunreal_player.exe"))
    args = ap.parse_args()
    os.makedirs(SHOTS, exist_ok=True)
    os.makedirs(COPY, exist_ok=True)
    results = {}
    s = Session(SCENE, log=os.path.join(F2A, "out", "capture.log"))
    try:
        s.call("character.drive", lod="full")
        neutral = grab(s, "neutral")
        shots = [(neutral, "neutral")]
        for emo in ["joy", "anger", "sadness", "amazement", "fear", "disgust"]:
            s.call("facial.set", emotion=emo, strength=1.0, fade_in_s=0.0)
            shots.append((grab(s, f"emo_{emo}"), emo))
        s.call("facial.set", clear=True)
        sheet(shots[:4] + [shots[0]] + shots[4:], "f2a_emotions", cols=4)
        vis = [(neutral, "neutral")]
        for v, t in [("aa", "viseme aa"), ("PP", "viseme PP (m b p)"), ("O", "viseme O"), ("U", "viseme U (oo)"),
                     ("E", "viseme E"), ("FF", "viseme FF"), ("SS", "viseme SS")]:
            s.call("facial.set", viseme=v, strength=1.0, fade_in_s=0.0)
            vis.append((grab(s, f"vis_{v}"), t))
        s.call("facial.set", clear=True)
        sheet(vis, "f2a_visemes", cols=4)
        # Lipsync: the same instants of line 1 / line 3, A2F bake vs fallback bake (held, speed 0).
        lip = []
        for line, times in [("l1_neutral", [0.47, 0.63, 1.10, 1.53]), ("l3_fear", [0.50, 1.20, 1.90])]:
            for t in times:
                for kind in ["a2f", "fallback"]:
                    s.call("facial.play", clip=os.path.join(LIPS, f"{line}.{kind}.yfacial.json"), layer="speech", start_s=t, speed=0.0,
                           fade_in_s=0.0)
                    lip.append((grab(s, f"lip_{line}_{kind}_{int(t * 100):03d}"), f"{line} t={t:.2f}s {kind}"))
        s.call("facial.set", clear=True)
        sheet(lip[:8], "f2a_lipsync_l1_a2f_vs_fallback", cols=4)
        sheet(lip[8:], "f2a_lipsync_l3_a2f_vs_fallback", cols=2)
        # before / after with an x8 difference for the strongest frames
        for a, b, name in [(neutral, shots[1][0], "neutral_vs_joy"), (neutral, lip[0][0], "neutral_vs_speech_a2f")]:
            x, y = Image.open(a).convert("RGB").crop(CROP), Image.open(b).convert("RGB").crop(CROP)
            pair = Image.new("RGB", (x.size[0] * 3, x.size[1]))
            pair.paste(label(x, "before (facial off)"), (0, 0))
            pair.paste(label(y, "after"), (x.size[0], 0))
            pair.paste(label(ImageChops.difference(x, y).point(lambda v: min(255, v * 8)), "|diff| x8"), (2 * x.size[0], 0))
            save(pair.resize((pair.size[0] // 2, pair.size[1] // 2)), f"f2a_{name}")
        results["facial_status"] = s.call("facial.status")
    finally:
        s.close()
    if os.path.isfile(args.base_exe):
        b = Session(SCENE, exe=args.base_exe, log=os.path.join(F2A, "out", "capture_base.log"))
        try:
            b.call("character.drive", lod="full")
            base = grab(b, "neutral_base_player")
        finally:
            b.close()
        results["neutral_vs_base_player_px"] = diff_pixels(neutral, base)
    results["never_vs_joy_then_clear_px"] = clear_check()
    with open(os.path.join(F2A, "results", "shots.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(results, f, indent=1)
    print(json.dumps({k: v for k, v in results.items() if k != "facial_status"}))


if __name__ == "__main__":
    main()
