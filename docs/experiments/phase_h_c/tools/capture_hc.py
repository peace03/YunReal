#!/usr/bin/env python3
"""Phase H-c visual evidence and ozz playback comparison capture tool.

Renders baked Kimodo-SOMA-RP-v1.2 clips (kimodo_walk, kimodo_slip, kimodo_fall) on YunReal's
Character Conditioner android (skyline_kimodo.character.json) via yunreal_player --mcp with:
  - YR_ANIM_OZZ=1 (ozz-animation SoA)
  - YR_ANIM_OZZ=compress (ozz AnimationOptimizer 0.5 mm)
  - default scalar CharacterRig

Produces:
  1. hc_ozz_filmstrip_walk_slip_fall.jpg  (3x5 multi-frame progression under YR_ANIM_OZZ=1)
  2. hc_retarget_soma77_vs_ozz.jpg        (source SOMA 77-joint 3D skeleton vs retargeted ozz render)
  3. hc_ozz_vs_scalar_and_proc.jpg        (Kimodo vs procedural walk + scalar vs ozz vs compress |diff| x8)
  4. hc_perf_and_memory.jpg               (download size, RTX 3070 peak VRAM/RAM, generation time chart)
  5. hc_{walk,slip,fall}_ozz.gif          (animated ozz playback clips -> %LOCALAPPDATA%/YunReal/phase_h_shots)

Saves full visual evidence into %LOCALAPPDATA%/YunReal/phase_h_shots/hc_* and commits the 4 small
representative JPGs into docs/experiments/phase_h_c/shots/.
"""
from __future__ import annotations

import copy
import json
import math
import os
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
HC = HERE.parent
REPO = HC.parent.parent.parent
OUT = HC / "out"
CAP = OUT / "cap"
SHOTS = HC / "shots"
LOCAL_SHOTS = Path(os.environ.get("LOCALAPPDATA", "")) / "YunReal" / "phase_h_shots"
PLAYER_EXE = REPO / "build" / "windows-msvc-release" / "apps" / "yunreal_player" / "yunreal_player.exe"


class McpSession:
    def __init__(self, scene: str, env_extra: dict[str, str] | None = None, log_path: Path | None = None):
        env = {k: v for k, v in os.environ.items() if k not in ("YR_ANIM_OZZ", "YR_SKINNED_LOD")}
        if env_extra:
            env.update(env_extra)
        # Ensure Vulkan SDK layers resolve
        sdk_root = Path(os.environ.get("LOCALAPPDATA", "")) / "YunReal" / "VulkanSDK"
        if sdk_root.is_dir():
            vers = sorted([p for p in sdk_root.iterdir() if p.is_dir()])
            if vers:
                env["VULKAN_SDK"] = str(vers[-1])
                env["VK_ADD_LAYER_PATH"] = str(vers[-1] / "Bin")
        cmd = [str(PLAYER_EXE), "--mcp", "--scene", scene, "--width", "1280", "--height", "720"]
        self.log = open(log_path or os.devnull, "w", encoding="utf-8", errors="replace")
        self.p = subprocess.Popen(
            cmd, cwd=str(REPO), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
            text=True, encoding="utf-8", bufsize=1, env=env,
        )
        self.i = 0
        self._rpc("initialize", {})

    def _rpc(self, method: str, params: dict[str, Any]):
        self.i += 1
        assert self.p.stdin and self.p.stdout
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.i, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError("yunreal_player exited unexpectedly")
        return json.loads(line)

    def call(self, tool: str, **args):
        r = self._rpc("tools/call", {"name": tool, "arguments": args})
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "")
        if res.get("isError", True):
            raise RuntimeError(f"{tool}: {text or r.get('error')}")
        try:
            return json.loads(text)
        except json.JSONDecodeError:
            return text

    def close(self):
        try:
            if self.p.stdin:
                self.p.stdin.close()
            self.p.wait(timeout=120)
        finally:
            self.log.close()


def build_showcase_scene() -> tuple[Path, int, int]:
    """Build showcase scene based on samples/skyline42/skyline42_pose.yun.scene.json."""
    base = json.loads((REPO / "samples" / "skyline42" / "skyline42_pose.yun.scene.json").read_text(encoding="utf-8"))
    # Keep environment entities (Systems, Sun, RoofSlab, Parapet*, etc.), replace character & camera entities.
    env_entities = [
        e for e in base["entities"]
        if "SkinnedCharacter" not in e.get("components", {}) and "Camera" not in e.get("components", {})
    ]
    # Rewrite relative material paths from samples/skyline42/ -> relative to docs/experiments/phase_h_c/out/
    rel_prefix = "../../../../samples/skyline42/"
    for e in env_entities:
        mr = e.get("components", {}).get("MeshRenderer")
        if mr and isinstance(mr.get("material"), str) and not mr["material"].startswith(".."):
            mr["material"] = rel_prefix + mr["material"]

    actor_main = {
        "id": "ActorMain",
        "components": {
            "Transform": {"position": [0.0, 0.0, -1.2], "rotation_euler_deg": [0.0, 0.0, 0.0]},
            "SkinnedCharacter": {
                "character": "skyline_kimodo.character.json",
                "path": [],
                "loop": True,
                "speed_mps": 1.2,
                "base_color": [0.58, 0.66, 0.74, 1.0],
                "roughness": 0.34,
                "metallic": 0.55,
                "pose_clip": "kimodo_walk",
                "pose_time_s": 0.5,
                "twist": "deform",
                "foot_ik": False,
            },
        },
        "tags": ["character"],
    }
    actor_proc = {
        "id": "ActorProc",
        "components": {
            "Transform": {"position": [1.3, 0.0, -1.2], "rotation_euler_deg": [0.0, 0.0, 0.0]},
            "SkinnedCharacter": {
                "character": "skyline_kimodo.character.json",
                "enabled": False,
                "path": [],
                "loop": True,
                "speed_mps": 1.2,
                "base_color": [0.76, 0.58, 0.44, 1.0],
                "roughness": 0.36,
                "metallic": 0.55,
                "pose_clip": "walk",
                "pose_time_s": 0.5,
                "twist": "deform",
                "foot_ik": False,
            },
        },
        "tags": ["character"],
    }

    cams = [
        {
            "id": "CamWalk",
            "components": {
                "Transform": {"position": [2.05, 1.28, 1.35], "rotation_euler_deg": [-9.0, 39.0, 0.0]},
                "Camera": {"fov_deg": 42.0, "near_plane": 0.05, "far_plane": 100.0, "primary": True},
            },
        },
        {
            "id": "CamSide",
            "components": {
                "Transform": {"position": [4.35, 1.38, 0.55], "rotation_euler_deg": [-10.0, 90.0, 0.0]},
                "Camera": {"fov_deg": 44.0, "near_plane": 0.05, "far_plane": 100.0, "primary": False},
            },
        },
        {
            "id": "CamCompare",
            "components": {
                "Transform": {"position": [0.65, 1.32, 2.35], "rotation_euler_deg": [-8.0, 0.0, 0.0]},
                "Camera": {"fov_deg": 44.0, "near_plane": 0.05, "far_plane": 100.0, "primary": False},
            },
        },
        {
            "id": "CamFallClose",
            "components": {
                "Transform": {"position": [2.75, 1.15, 2.75], "rotation_euler_deg": [-18.0, 62.0, 0.0]},
                "Camera": {"fov_deg": 42.0, "near_plane": 0.05, "far_plane": 100.0, "primary": False},
            },
        },
    ]

    main_idx = len(env_entities)
    proc_idx = len(env_entities) + 1
    doc = copy.deepcopy(base)
    doc["$schema"] = "../../../../schemas/yun.scene.schema.json"
    doc["entities"] = env_entities + [actor_main, actor_proc] + cams

    scene_path = OUT / "hc_showcase.yun.scene.json"
    scene_path.write_text(json.dumps(doc, indent=1), encoding="utf-8")
    return scene_path, main_idx, proc_idx


def grab(sess: McpSession, tag: str, cam: str, w: int = 960, h: int = 540, frames: int = 16) -> Image.Image:
    rel = f"docs/experiments/phase_h_c/out/cap/{tag}"
    sess.call("render.capture_aov", width=w, height=h, aovs=["lit"], frames=frames, output_dir=rel, camera_entity=cam)
    src = REPO / rel
    png = next(p for p in sorted(src.iterdir()) if p.suffix == ".png")
    return Image.open(png).convert("RGB")


def set_pose(sess: McpSession, idx: int, clip: str, t: float, enabled: bool = True):
    sess.call(
        "scene.patch",
        patch=[
            {"op": "replace", "path": f"/entities/{idx}/components/SkinnedCharacter/enabled", "value": enabled},
            {"op": "replace", "path": f"/entities/{idx}/components/SkinnedCharacter/pose_clip", "value": clip},
            {"op": "replace", "path": f"/entities/{idx}/components/SkinnedCharacter/pose_time_s", "value": float(t)},
        ],
    )


def render_soma77_skeleton_panel(npz_path: Path, frame_idx: int, cam_mode: str, size: tuple[int, int]) -> Image.Image:
    """Render 3D wireframe projection of source SOMA 77-joint posed_joints at matching camera angle."""
    z = np.load(npz_path, allow_pickle=False)
    pj = z["posed_joints"][frame_idx].astype(np.float64)  # (77, 3)
    parents = z["parent_indices"].astype(int)
    names = [str(x) for x in z["joint_names"].tolist()]

    # Center horizontally for walk (matches in-place pose_clip), keep z progression for slip/fall.
    pts = pj.copy()
    if cam_mode == "walk":
        pts[:, 0] -= pts[0, 0]
        pts[:, 2] -= pts[0, 2]
        cam_pos = np.array([2.05, 1.28, 2.55])
        target = np.array([0.0, 0.88, 0.0])
    else:
        pts[:, 2] -= 1.2
        cam_pos = np.array([4.35, 1.38, 0.55])
        target = np.array([0.0, 0.72, 0.55])

    fwd = target - cam_pos
    fwd /= np.linalg.norm(fwd)
    right = np.cross(fwd, np.array([0.0, 1.0, 0.0]))
    right /= np.linalg.norm(right)
    up = np.cross(right, fwd)

    W, H = size
    fov = math.radians(44.0)
    f = (H * 0.5) / math.tan(fov * 0.5)

    def proj(p: np.ndarray):
        d = p - cam_pos
        cz = float(np.dot(d, fwd))
        if cz <= 0.1:
            return None
        cx = float(np.dot(d, right))
        cy = float(np.dot(d, up))
        u = W * 0.5 + f * (cx / cz)
        v = H * 0.5 - f * (cy / cz)
        return (u, v)

    img = Image.new("RGB", (W, H), (22, 26, 34))
    dr = ImageDraw.Draw(img)

    # Floor grid (y = 0)
    for gx in np.linspace(-2.0, 2.0, 9):
        p0, p1 = proj(np.array([gx, 0.0, -2.0])), proj(np.array([gx, 0.0, 3.0]))
        if p0 and p1:
            dr.line([p0, p1], fill=(42, 48, 60), width=1)
    for gz in np.linspace(-2.0, 3.0, 11):
        p0, p1 = proj(np.array([-2.0, 0.0, gz])), proj(np.array([2.0, 0.0, gz]))
        if p0 and p1:
            dr.line([p0, p1], fill=(42, 48, 60), width=1)

    # Draw bones color-coded by side (Left=cyan, Right=orange, Center=white)
    for j in range(len(pts)):
        p = parents[j]
        if p < 0:
            continue
        a, b = proj(pts[p]), proj(pts[j])
        if not a or not b:
            continue
        nm = names[j]
        is_finger = "Hand" in nm and nm not in ("LeftHand", "RightHand")
        if nm.startswith("Left"):
            col = (80, 200, 255) if not is_finger else (60, 140, 180)
        elif nm.startswith("Right"):
            col = (255, 165, 80) if not is_finger else (180, 120, 65)
        else:
            col = (235, 240, 248)
        dr.line([a, b], fill=col, width=2 if is_finger else 4)

    for j in range(len(pts)):
        nm = names[j]
        if "Hand" in nm and nm not in ("LeftHand", "RightHand"):
            continue
        pt = proj(pts[j])
        if pt:
            r = 4 if j == 0 else 3
            dr.ellipse((pt[0] - r, pt[1] - r, pt[0] + r, pt[1] + r), fill=(255, 255, 255))

    return img


def make_perf_chart(reports: dict[str, Any], out_path: Path) -> None:
    """Render crisp visual summary chart of Phase H-c measurements."""
    W, H = 1280, 720
    img = Image.new("RGB", (W, H), (18, 22, 28))
    dr = ImageDraw.Draw(img)

    dr.rectangle((0, 0, W, 62), fill=(28, 35, 46))
    dr.text((24, 18), "YunReal Phase H-c (pack:motion): Kimodo-SOMA-RP v1.2 Offline RTX 3070 8GB (TEXT_ENCODER_DEVICE=cpu)", fill=(240, 244, 248))
    dr.text((24, 38), "Ungated Apache-2.0 Qwen3-0.6B Adapter vs Upstream Gated Meta-Llama-3-8B Reference", fill=(150, 175, 200))

    # Panel 1: VRAM comparison bar chart
    px, py, pw, ph = 30, 86, 590, 285
    dr.rectangle((px, py, px + pw, py + ph), fill=(26, 31, 40), outline=(55, 65, 82))
    dr.text((px + 16, py + 12), "Peak GPU VRAM (GiB) - RTX 3070 Laptop 8 GB Limit", fill=(230, 236, 244))
    fp32_vram = reports["walk_fp32"]["memory_mb"]["peak_vram_reserved"] / 1024.0
    bf16_vram = reports["walk_bf16"]["memory_mb"]["peak_vram_reserved"] / 1024.0
    vram_bars = [
        ("Upstream Llama-3 GPU (ref)", 17.2, (215, 85, 85)),
        ("8 GB RTX 3070 Limit", 8.0, (120, 130, 145)),
        ("Qwen3 CPU + Kimodo fp32", fp32_vram, (72, 178, 235)),
        ("Qwen3 CPU + Kimodo bf16", bf16_vram, (78, 210, 140)),
    ]
    max_v = 18.0
    for i, (lbl, val, col) in enumerate(vram_bars):
        by = py + 52 + i * 54
        dr.text((px + 16, by), lbl, fill=(215, 222, 232))
        bw = int((val / max_v) * 350)
        dr.rectangle((px + 205, by - 2, px + 205 + bw, by + 22), fill=col)
        dr.text((px + 212 + bw, by + 2), f"{val:.2f} GiB", fill=(245, 248, 252))

    # Panel 2: Download size comparison
    px2 = 650
    dr.rectangle((px2, py, px2 + pw, py + ph), fill=(26, 31, 40), outline=(55, 65, 82))
    dr.text((px2 + 16, py + 12), "Model Weights Download Size (GB)", fill=(230, 236, 244))
    dl_bars = [
        ("Upstream Llama-3 + Kimodo", 17.57, (215, 85, 85)),
        ("pack:motion Total (19 files)", 2.41, (72, 178, 235)),
        ("  Kimodo-SOMA-RP v1.2", 1.13, (115, 165, 235)),
        ("  Qwen3-Emb-0.6B + Adapter", 1.28, (78, 210, 140)),
    ]
    for i, (lbl, val, col) in enumerate(dl_bars):
        by = py + 52 + i * 54
        dr.text((px2 + 16, by), lbl, fill=(215, 222, 232))
        bw = int((val / 18.0) * 350)
        dr.rectangle((px2 + 205, by - 2, px2 + 205 + bw, by + 22), fill=col)
        dr.text((px2 + 212 + bw, by + 2), f"{val:.2f} GB", fill=(245, 248, 252))

    # Panel 3: Generation time breakdown (quiet single-run measurements)
    py3 = 392
    dr.rectangle((px, py3, px + pw, py3 + 295), fill=(26, 31, 40), outline=(55, 65, 82))
    dr.text((px + 16, py3 + 12), "Offline Generation Time (4.0 s / 120 frames, 50 steps, CPU Text Enc)", fill=(230, 236, 244))
    t_rows = [
        ("fp32 (walk, quiet)", reports["walk_fp32"]),
        ("bf16 (walk, quiet)", reports["walk_bf16"]),
        ("fp32 (slip, under load)", reports["slip_fp32"]),
        ("fp32 (fall, under load)", reports["fall_fp32"]),
    ]
    for i, (lbl, rep) in enumerate(t_rows):
        by = py3 + 52 + i * 56
        ts = rep["timing_s"]
        mem = rep["memory_mb"]
        dr.text((px + 16, by), lbl, fill=(220, 226, 236))
        dr.text(
            (px + 200, by),
            f"text(CPU) {ts['text_encode']:.2f}s | denoise(GPU) {ts['diffusion_denoise']:.2f}s | RAM {mem['peak_rss']:.0f} MiB",
            fill=(155, 215, 245),
        )
        # Denoise bar (scale 10s -> 350px)
        bw = min(350, int((ts["diffusion_denoise"] / 10.0) * 350))
        dr.rectangle((px + 200, by + 18, px + 200 + bw, by + 32), fill=(78, 210, 140))

    # Panel 4: Retargeting & ozz-animation summary
    dr.rectangle((px2, py3, px2 + pw, py3 + 295), fill=(26, 31, 40), outline=(55, 65, 82))
    dr.text((px2 + 16, py3 + 12), "SOMA-77 -> Character Conditioner / ozz-animation Playback", fill=(230, 236, 244))
    lines = [
        "Skeleton: somaskel77 (77 joints) -> skyline_android (59 joints)",
        "Mapped animated joints: 52 (22 body + 30 fingers)",
        "Deform twist joints: 6 (driven by CharacterRig::apply_twist)",
        f"Baked GLB (7 existing + 3 Kimodo clips): {reports['retarget']['out_glb_bytes']/1e6:.2f} MB",
        f"Scalar vs YR_ANIM_OZZ=1 max pixel diff: {reports['ozz_diff']['scalar_vs_ozz']['max']}/255 ({reports['ozz_diff']['scalar_vs_ozz']['pixels_over_8']} px > 8)",
        f"YR_ANIM_OZZ=1 vs compress max pixel diff: {reports['ozz_diff']['ozz_vs_compress']['max']}/255 ({reports['ozz_diff']['ozz_vs_compress']['pixels_over_8']} px > 8)",
        "Quality cost (Qwen3 adapter vs gated Llama-3-8B, upstream 64-prompt eval):",
        "  TMR Sim 0.8226 vs 0.8329 (98.8%) | R@1 67.2% (tie) | R@5 93.8% (tie)",
        "  Official Llama-3-8B NOT run (manual HF gate, guardrail respected).",
    ]
    for i, ln in enumerate(lines):
        dr.text((px2 + 16, py3 + 48 + i * 25), ln, fill=(210, 220, 232))

    img.save(out_path, quality=92)


def main() -> int:
    SHOTS.mkdir(parents=True, exist_ok=True)
    LOCAL_SHOTS.mkdir(parents=True, exist_ok=True)
    CAP.mkdir(parents=True, exist_ok=True)

    scene_path, main_idx, proc_idx = build_showcase_scene()
    scene_rel = str(scene_path.relative_to(REPO)).replace("\\", "/")

    # 1. YR_ANIM_OZZ=1 session: filmstrip + retarget comparisons + GIFs + procedural comparison
    log_ozz = OUT / "cap_ozz.log"
    sess = McpSession(scene_rel, env_extra={"YR_ANIM_OZZ": "1"}, log_path=log_ozz)
    try:
        sess.call("render.profile_frame", frames=1, warmup_frames=0)

        # Filmstrip 3x5 (walk, slip, fall)
        film_specs = [
            ("kimodo_walk", "CamWalk", [0.20, 0.70, 1.20, 1.70, 2.20]),
            ("kimodo_slip", "CamSide", [1.60, 2.40, 2.90, 3.13, 3.60]),
            ("kimodo_fall", "CamSide", [1.00, 1.80, 2.30, 2.80, 3.60]),
        ]
        tw, th = 420, 240
        film = Image.new("RGB", (tw * 5 + 40, th * 3 + 110), (16, 18, 24))
        fdr = ImageDraw.Draw(film)
        fdr.text((12, 8), "YunReal ozz-animation (YR_ANIM_OZZ=1) Playback of Kimodo-SOMA-RP v1.2 Motions (somaskel77 -> Character Conditioner)", fill=(240, 244, 248))

        retarget_imgs: dict[str, Image.Image] = {}
        for row, (clip, cam, times) in enumerate(film_specs):
            y0 = 36 + row * (th + 24)
            fdr.text((12, y0 - 18), f"{clip} ({cam}, YR_ANIM_OZZ=1)", fill=(160, 210, 250))
            for col, t in enumerate(times):
                set_pose(sess, main_idx, clip, t, enabled=True)
                im = grab(sess, f"film_{clip}_{col}", cam, w=840, h=480, frames=14)
                film.paste(im.resize((tw, th), Image.LANCZOS), (8 + col * (tw + 6), y0))
                fdr.text((14 + col * (tw + 6), y0 + 6), f"t={t:.2f}s", fill=(255, 255, 180))
                if (clip == "kimodo_walk" and col == 1) or (clip == "kimodo_slip" and col == 3) or (clip == "kimodo_fall" and col == 4):
                    retarget_imgs[clip] = im

        # Side-by-side Kimodo walk vs Procedural walk at 3 stride phases
        proc_tiles = []
        for idx_p, t in enumerate((0.15, 0.45, 0.75)):
            set_pose(sess, main_idx, "kimodo_walk", t + 0.5, enabled=True)
            set_pose(sess, proc_idx, "walk", t, enabled=True)
            proc_tiles.append(grab(sess, f"cmp_proc_{idx_p}", "CamCompare", w=640, h=360, frames=14))
        set_pose(sess, proc_idx, "walk", 0.0, enabled=False)

        # Single hero pose for Scalar vs OZZ vs Compress diff (fall mid-impact at t=2.30s on CamFallClose)
        set_pose(sess, main_idx, "kimodo_fall", 2.30, enabled=True)
        img_ozz = grab(sess, "diff_ozz", "CamFallClose", w=960, h=540, frames=20)

        # Animated GIFs (16 frames each, smooth playback saved to LOCAL_SHOTS)
        for clip, cam, t0, t1 in (
            ("kimodo_walk", "CamWalk", 0.2, 2.2),
            ("kimodo_slip", "CamSide", 1.8, 3.8),
            ("kimodo_fall", "CamSide", 1.0, 3.8),
        ):
            gif_frames = []
            for k, t in enumerate(np.linspace(t0, t1, 16)):
                set_pose(sess, main_idx, clip, float(t), enabled=True)
                fr = grab(sess, f"gif_{clip}_{k:02d}", cam, w=640, h=360, frames=8)
                gif_frames.append(fr)
            gif_frames[0].save(
                LOCAL_SHOTS / f"hc_{clip}_ozz.gif",
                save_all=True,
                append_images=gif_frames[1:],
                duration=125,
                loop=0,
            )
    finally:
        sess.close()

    # 2. Scalar default session (YR_ANIM_OZZ unset) for exact pixel diff vs OZZ
    sess_sc = McpSession(scene_rel, env_extra={}, log_path=OUT / "cap_scalar.log")
    try:
        sess_sc.call("render.profile_frame", frames=1, warmup_frames=0)
        set_pose(sess_sc, main_idx, "kimodo_fall", 2.30, enabled=True)
        img_scalar = grab(sess_sc, "diff_scalar", "CamFallClose", w=960, h=540, frames=20)
    finally:
        sess_sc.close()

    # 3. YR_ANIM_OZZ=compress session (0.5 mm AnimationOptimizer)
    sess_cp = McpSession(scene_rel, env_extra={"YR_ANIM_OZZ": "compress"}, log_path=OUT / "cap_compress.log")
    try:
        sess_cp.call("render.profile_frame", frames=1, warmup_frames=0)
        set_pose(sess_cp, main_idx, "kimodo_fall", 2.30, enabled=True)
        img_comp = grab(sess_cp, "diff_compress", "CamFallClose", w=960, h=540, frames=20)
    finally:
        sess_cp.close()

    # Save Shot 1: Filmstrip
    s1 = SHOTS / "hc_ozz_filmstrip_walk_slip_fall.jpg"
    film.save(s1, quality=88)

    # Save Shot 2: Source SOMA 77-joint 3D skeleton vs Retargeted YunReal ozz render
    pw, ph = 520, 300
    s2_img = Image.new("RGB", (pw * 2 + 30, ph * 3 + 100), (16, 18, 24))
    dr2 = ImageDraw.Draw(s2_img)
    dr2.text((14, 8), "Retargeting Fidelity: Source Kimodo somaskel77 (77 joints) vs Retargeted YunReal ozz Render (59 joints)", fill=(240, 244, 248))
    pairs = [
        ("kimodo_walk", OUT / "hc_walk.npz", int(round(0.70 * 30)), "walk", "Walk (t=0.70s)"),
        ("kimodo_slip", OUT / "hc_slip.npz", int(round(3.13 * 30)), "side", "Slip & Arm Flail (t=3.13s)"),
        ("kimodo_fall", OUT / "hc_fall.npz", int(round(3.60 * 30)), "side", "Fall on Ground (t=3.60s)"),
    ]
    for row, (clip, npz_p, fidx, mode, lbl) in enumerate(pairs):
        y0 = 36 + row * (ph + 22)
        skel_im = render_soma77_skeleton_panel(npz_p, fidx, mode, (pw, ph))
        oz_im = retarget_imgs[clip].resize((pw, ph), Image.LANCZOS)
        s2_img.paste(skel_im, (10, y0))
        s2_img.paste(oz_im, (pw + 20, y0))
        dr2.text((16, y0 + 6), f"Source SOMA-77: {lbl}", fill=(120, 225, 255))
        dr2.text((pw + 26, y0 + 6), f"YunReal ozz (YR_ANIM_OZZ=1): {lbl}", fill=(255, 235, 140))
    s2 = SHOTS / "hc_retarget_soma77_vs_ozz.jpg"
    s2_img.save(s2, quality=88)

    # Compute pixel diffs between scalar / ozz / ozz_compress
    a_sc = np.asarray(img_scalar, dtype=np.int16)
    a_oz = np.asarray(img_ozz, dtype=np.int16)
    a_cp = np.asarray(img_comp, dtype=np.int16)
    d_so = np.abs(a_sc - a_oz).max(axis=2)
    d_oc = np.abs(a_oz - a_cp).max(axis=2)
    ozz_diff = {
        "scalar_vs_ozz": {
            "pixels_differing": int((d_so > 0).sum()),
            "pixels_over_8": int((d_so > 8).sum()),
            "max": int(d_so.max()),
        },
        "ozz_vs_compress": {
            "pixels_differing": int((d_oc > 0).sum()),
            "pixels_over_8": int((d_oc > 8).sum()),
            "max": int(d_oc.max()),
        },
    }

    # Save Shot 3: Kimodo vs Procedural walk (top) + Scalar vs OZZ vs Compress diff (bottom)
    cw, ch = 480, 270
    s3_img = Image.new("RGB", (cw * 3 + 32, ch * 2 + 86), (16, 18, 24))
    dr3 = ImageDraw.Draw(s3_img)
    dr3.text((12, 8), "Top: Kimodo Walk (left, steel-blue) vs Procedural Walk (right, bronze) under YR_ANIM_OZZ=1", fill=(235, 242, 250))
    for i, im in enumerate(proc_tiles):
        s3_img.paste(im.resize((cw, ch), Image.LANCZOS), (8 + i * (cw + 8), 30))
        dr3.text((14 + i * (cw + 8), 36), f"Stride phase {i+1}/3", fill=(255, 255, 180))

    y_bot = 30 + ch + 34
    dr3.text(
        (12, y_bot - 22),
        f"Bottom (kimodo_fall t=2.30s): Scalar vs YR_ANIM_OZZ=1 (max diff {ozz_diff['scalar_vs_ozz']['max']}/255, >8: {ozz_diff['scalar_vs_ozz']['pixels_over_8']} px) | OZZ vs Compress (max {ozz_diff['ozz_vs_compress']['max']}/255)",
        fill=(180, 225, 255),
    )
    diff_vis = Image.fromarray(np.stack([np.clip(d_so * 8, 0, 255)] * 3, axis=-1).astype(np.uint8))
    for i, (im, lbl) in enumerate(
        ((img_scalar, "Scalar CharacterRig"), (img_ozz, "YR_ANIM_OZZ=1 (ozz SoA)"), (diff_vis, "|Scalar - OZZ| x8"))
    ):
        s3_img.paste(im.resize((cw, ch), Image.LANCZOS), (8 + i * (cw + 8), y_bot))
        dr3.text((14 + i * (cw + 8), y_bot + 6), lbl, fill=(255, 240, 170))
    s3 = SHOTS / "hc_ozz_vs_scalar_and_proc.jpg"
    s3_img.save(s3, quality=88)

    # Save Shot 4: Perf & Memory chart
    walk_q = OUT / "hc_walk_quiet_report.json"
    walk_bf = OUT / "hc_walk_bf16_report.json"
    reports = {
        "walk_fp32": json.loads((walk_q if walk_q.is_file() else OUT / "hc_walk_report.json").read_text(encoding="utf-8")),
        "walk_bf16": json.loads((walk_bf if walk_bf.is_file() else OUT / "hc_walk_report.json").read_text(encoding="utf-8")),
        "slip_fp32": json.loads((OUT / "hc_slip_report.json").read_text(encoding="utf-8")),
        "fall_fp32": json.loads((OUT / "hc_fall_report.json").read_text(encoding="utf-8")),
        "retarget": json.loads((OUT / "retarget_report.json").read_text(encoding="utf-8")),
        "ozz_diff": ozz_diff,
    }
    s4 = SHOTS / "hc_perf_and_memory.jpg"
    make_perf_chart(reports, s4)

    # Copy all 4 shots to %LOCALAPPDATA%\YunReal\phase_h_shots\
    for p in (s1, s2, s3, s4):
        shutil.copy2(p, LOCAL_SHOTS / p.name)

    # Check Vulkan validation errors across all player logs
    val_errs = 0
    for lg in (OUT / "cap_ozz.log", OUT / "cap_scalar.log", OUT / "cap_compress.log"):
        if lg.is_file():
            txt = lg.read_text(encoding="utf-8", errors="replace")
            val_errs += txt.count("Validation Error") + txt.count("VUID-")

    summary = {"ozz_diff": ozz_diff, "validation_errors": val_errs, "shots": [str(p) for p in (s1, s2, s3, s4)], "local_shots_dir": str(LOCAL_SHOTS)}
    (OUT / "capture_summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(json.dumps(summary, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
