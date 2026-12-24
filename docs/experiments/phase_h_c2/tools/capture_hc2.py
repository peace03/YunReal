#!/usr/bin/env python3
"""Phase H-c2 captures: official-encoder walk / slip / fall retargeted onto the ozz skeleton.

Run motion_gen.py first (out/{walk,slip,fall}_miss.npz), then:
  python -P docs/experiments/phase_h_c2/tools/capture_hc2.py [player.exe]
Writes hc2_* into %LOCALAPPDATA%/YunReal/phase_h_shots and the filmstrip into ../shots.
"""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]
sys.path.insert(0, str(REPO / "docs" / "experiments" / "phase_h_c" / "tools"))
import capture_hc as hc  # noqa: E402

OUT = HERE.parent / "out"
hc.OUT = OUT
hc.PLAYER_EXE = Path(sys.argv[1]) if len(sys.argv) > 1 else (
    REPO / "build" / "windows-msvc-debug" / "apps" / "yunreal_player" / "yunreal_player.exe")
CLIPS = [("walk", "CamWalk", "split", 0.2, 2.2), ("slip", "CamSide", "pelvis", 0.6, 3.6), ("fall", "CamSide", "pelvis", 0.8, 3.8)]


def main() -> int:
    hc.LOCAL_SHOTS.mkdir(parents=True, exist_ok=True)
    cmd = [sys.executable, "-P", str(REPO / "packs/motion/tools/soma_retarget.py"),
           "--character", str(REPO / "samples/skyline42/characters/skyline_android.character.json"),
           "--out-character", str(OUT / "skyline_kimodo.character.json")]
    for clip, _, mode, _, _ in CLIPS:
        cmd += ["--clip", f"kimodo_{clip}={OUT / f'{clip}_miss.npz'}:{mode}"]
    subprocess.run(cmd, check=True, cwd=REPO)

    scene, main_idx, _ = hc.build_showcase_scene()
    rel = scene.relative_to(REPO).as_posix()
    log = OUT / "cap.log"
    sess = hc.McpSession(rel, env_extra={"YR_ANIM_OZZ": "1"}, log_path=log)

    def grab(tag: str, cam: str, w: int, h: int, frames: int) -> Image.Image:
        out = f"docs/experiments/phase_h_c2/out/cap/{tag}"
        sess.call("render.capture_aov", width=w, height=h, aovs=["lit"], frames=frames, output_dir=out, camera_entity=cam)
        return Image.open(next(p for p in sorted((REPO / out).iterdir()) if p.suffix == ".png")).convert("RGB")

    tw, th = 420, 240
    film = Image.new("RGB", (tw * 5 + 40, th * 3 + 110), (16, 18, 24))
    draw = ImageDraw.Draw(film)
    draw.text((12, 8), "Kimodo-SOMA-RP v1.2 + official LLM2Vec / Llama 3 8B encoder (CPU), YR_ANIM_OZZ=1. Built with Meta Llama 3",
              fill=(240, 244, 248))
    try:
        sess.call("render.profile_frame", frames=1, warmup_frames=0)
        for row, (clip, cam, _, t0, t1) in enumerate(CLIPS):
            y0 = 36 + row * (th + 24)
            draw.text((12, y0 - 18), f"kimodo_{clip}", fill=(160, 210, 250))
            for col, t in enumerate(np.linspace(t0, t1, 5)):
                hc.set_pose(sess, main_idx, f"kimodo_{clip}", float(t))
                film.paste(grab(f"film_{clip}_{col}", cam, 840, 480, 14).resize((tw, th), Image.LANCZOS), (8 + col * (tw + 6), y0))
                draw.text((14 + col * (tw + 6), y0 + 6), f"t={t:.2f}s", fill=(255, 255, 180))
            gif = []
            for k, t in enumerate(np.linspace(t0, t1, 16)):
                hc.set_pose(sess, main_idx, f"kimodo_{clip}", float(t))
                gif.append(grab(f"gif_{clip}_{k:02d}", cam, 640, 360, 8))
            gif[0].save(hc.LOCAL_SHOTS / f"hc2_{clip}_ozz.gif", save_all=True, append_images=gif[1:], duration=190, loop=0)
    finally:
        sess.close()
    name = "hc2_official_encoder_walk_slip_fall.jpg"
    film.save(HERE.parent / "shots" / name, quality=88)
    film.save(hc.LOCAL_SHOTS / name, quality=92)
    text = log.read_text(encoding="utf-8", errors="replace")
    print("validation errors:", text.count("Validation Error") + text.count("VUID-"))
    print("shots:", hc.LOCAL_SHOTS)
    return 0


if __name__ == "__main__":
    sys.exit(main())
