#!/usr/bin/env python3
"""Offline unit tests for pack:motion (Phase H-c).

Runs without downloaded model weights or GPU:
  1. Manifest validation (packs/packs.json `motion` entry, pinned SHA-256, auth=none, gated consent URL).
  2. Guardrail enforcement (uncached prompt without local Llama prints the consent URL).
  3. SOMA 77-joint -> Character Conditioner retargeting math:
     - Standard T-pose identity maps target A-pose arms horizontally to T-pose (y-delta < 1 cm).
     - Arms lowered 90 deg from T-pose map target arms straight down (-Y).
     - Quaternion hemisphere continuity across frames (dot >= 0).
     - Floor grounding prevents negative floor penetration during a fall.
     - GLB + .character.json bake round-trip preserves skin, twist joints untouched, valid GLB accessors.
  4. `yunreal setup --clean-cache motion` on an isolated temp cache removes weights + venv + src cleanly.
"""
from __future__ import annotations

import json
import math
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent.parent
sys.path.insert(0, str(HERE))

import soma_retarget as sr  # noqa: E402


def _rot_z(deg: float) -> np.ndarray:
    rad = math.radians(deg)
    c, s = math.cos(rad), math.sin(rad)
    return np.array([[c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]], dtype=np.float64)


def _rot_x(deg: float) -> np.ndarray:
    rad = math.radians(deg)
    c, s = math.cos(rad), math.sin(rad)
    return np.array([[1.0, 0.0, 0.0], [0.0, c, -s], [0.0, s, c]], dtype=np.float64)


def test_manifest_and_guardrail() -> None:
    manifest = json.loads((REPO / "packs" / "packs.json").read_text(encoding="utf-8"))
    p = manifest["packs"]["motion"]
    assert p["status"] == "available"
    assert p["local_only"] is True
    assert p["redistributable"] is False
    assert p["auth"] == "none"
    assert p["license"]["class"] == "terms"
    assert p["license"]["requires_acceptance"] is True
    assert "nvidia-open-model-license" in p["license"]["terms_url"]
    assert len(p["files"]) == 17
    for f in p["files"]:
        assert len(f["sha256"]) == 64 and f["url"].startswith("https://")
        assert "meta-llama/" not in f["url"], "Gated Llama 3 is never part of the anonymous setup download"
    assert p["commercial_tier"] == "production"
    assert p["base_model"][0]["id"] == "meta-llama/Meta-Llama-3-8B-Instruct"
    assert any("Built with Meta Llama 3" in o for o in p["base_model"][0]["license"]["obligations"])
    gated = p["x_gated_optional"]["llama3_8b_instruct"]
    assert gated["consent_url"] == "https://huggingface.co/meta-llama/Meta-Llama-3-8B-Instruct"
    assert len(gated["sha256"]) == 7

    # Guardrail: a prompt that is not cached and no local Llama must fail and report the consent URL.
    with tempfile.TemporaryDirectory(prefix="yr_hc_guard_") as tmp:
        r = subprocess.run(
            [sys.executable, "-P", str(HERE / "motion_gen.py"), "--prompt", "A person walks.", "--encode-only",
             "--pack-dir", tmp, "--embed-cache", str(Path(tmp) / "cache")],
            capture_output=True,
            text=True,
        )
        assert r.returncode != 0
        assert "https://huggingface.co/meta-llama/Meta-Llama-3-8B-Instruct" in (r.stderr + r.stdout)


def test_soma77_retarget_math_and_glb() -> None:
    base_char = REPO / "samples" / "skyline42" / "characters" / "skyline_android.character.json"
    base_glb = REPO / "samples" / "skyline42" / "characters" / "skyline_android.glb"
    gltf, _ = sr.read_glb(base_glb)
    skel = sr.extract_target_skeleton(gltf)
    assert len(skel["names"]) == 59

    # Build a synthetic 30-frame somaskel77 motion:
    # Frame 0: exact standard T-pose (R = I)
    # Frame 10: arms lowered 90 deg to sides
    # Frame 20..29: simulated fall (pelvis drops to 0.15 m, pitched backward 80 deg)
    T = 30
    soma_names = [nm for nm, _ in sr.SOMA77_PARENTS]
    sidx = {nm: i for i, nm in enumerate(soma_names)}
    R = np.broadcast_to(np.eye(3, dtype=np.float64)[None, None, :, :], (T, 77, 3, 3)).copy()
    root_pos = np.zeros((T, 3), dtype=np.float64)
    root_pos[:, 1] = 0.95
    fc = np.ones((T, 6), dtype=np.float32)

    # Frame 10: left arm down (-90 deg around Z), right arm down (+90 deg around Z)
    for nm in ("LeftArm", "LeftForeArm", "LeftHand"):
        R[10, sidx[nm]] = _rot_z(-90.0)
    for nm in ("RightArm", "RightForeArm", "RightHand"):
        R[10, sidx[nm]] = _rot_z(90.0)

    # Frame 20..29: forward slip then backward fall to floor
    for t in range(15, T):
        a = (t - 15) / float(T - 16)
        root_pos[t, 2] = 0.5 * a
        root_pos[t, 1] = 0.95 * (1.0 - 0.85 * a)
        tilt = _rot_x(-80.0 * a)
        for j in range(77):
            R[t, j] = tilt @ R[t, j]
        if a > 0.5:
            fc[t, :] = 0.0

    tpose = sr._default_soma77_tpose()
    npz_dict = {
        "std_global_rot_mats": R.astype(np.float32),
        "root_positions": root_pos.astype(np.float32),
        "tpose_joints": tpose.astype(np.float32),
        "foot_contacts": fc,
        "joint_names": np.array(soma_names),
        "fps": np.array([30.0], dtype=np.float32),
    }

    clip = sr.retarget_soma77_to_target(npz_dict, skel, clip_name="test_synth", root_motion="pelvis")
    assert clip["mapped_joints"] == 52  # 22 body + 30 fingers; twist joints untouched
    fk = clip["fk_positions"]
    tidx = skel["name_to_idx"]

    # Check 1: Frame 0 (SOMA T-pose) raises A-pose arms horizontally to T-pose!
    l_arm_dir = sr._norm(fk[0, tidx["lowerarm_l"]] - fk[0, tidx["upperarm_l"]])
    r_arm_dir = sr._norm(fk[0, tidx["lowerarm_r"]] - fk[0, tidx["upperarm_r"]])
    assert l_arm_dir[0] > 0.99 and abs(l_arm_dir[1]) < 0.05, f"Expected +X T-pose left arm, got {l_arm_dir}"
    assert r_arm_dir[0] < -0.99 and abs(r_arm_dir[1]) < 0.05, f"Expected -X T-pose right arm, got {r_arm_dir}"

    # Check 2: Frame 10 (arms down 90 deg) points both upper arms straight down (-Y)!
    l_down = sr._norm(fk[10, tidx["lowerarm_l"]] - fk[10, tidx["upperarm_l"]])
    r_down = sr._norm(fk[10, tidx["lowerarm_r"]] - fk[10, tidx["upperarm_r"]])
    assert l_down[1] < -0.99 and r_down[1] < -0.99, f"Expected -Y arms down, got {l_down}, {r_down}"

    # Check 3: Quaternion hemisphere continuity across all joints & frames
    q = clip["quats"]
    dots = np.sum(q[:-1] * q[1:], axis=-1)
    assert float(np.min(dots)) >= -1e-5, f"Quaternion sign flip detected: min dot {np.min(dots)}"

    # Check 4: Twist joints remain untouched (not in animated_rot_joints)
    twist_indices = {tidx[nm] for nm in skel["names"] if "twist" in nm}
    assert len(twist_indices) == 6
    assert not (twist_indices & set(clip["animated_rot_joints"]))

    # Check 5: Floor grounding prevents body penetration below -0.015 m
    assert clip["stats"]["min_body_y_m"] >= -0.015, f"Floor penetration: {clip['stats']}"

    # Check 6: GLB + .character.json bake round-trip
    with tempfile.TemporaryDirectory(prefix="yr_hc_bake_") as tmp:
        tmp_p = Path(tmp)
        npz_path = tmp_p / "synth.npz"
        np.savez(npz_path, **npz_dict)
        out_char = tmp_p / "baked.character.json"
        rep = sr.bake_clips_into_character(base_char, [("kimodo_synth", npz_path, "pelvis")], out_char)
        out_glb = Path(rep["out_glb"])
        assert out_glb.is_file() and out_char.is_file()
        for product in (out_glb, out_char):
            side = product.with_name(product.name + ".ai.json")
            assert json.loads(side.read_text(encoding="utf-8")) == {"ai_packs": ["motion"]}
        gltf2, bin2 = sr.read_glb(out_glb)
        names = [a["name"] for a in gltf2["animations"]]
        assert "kimodo_synth" in names
        assert gltf2["buffers"][0]["byteLength"] == len(bin2)
        for acc in gltf2["accessors"]:
            bv = gltf2["bufferViews"][acc["bufferView"]]
            assert bv["byteOffset"] + bv["byteLength"] <= len(bin2)


def test_clean_cache_temp_root() -> None:
    with tempfile.TemporaryDirectory(prefix="yr_hc_clean_") as tmp:
        pack_dir = Path(tmp) / "kimodo-soma-rp-v1.2"
        (pack_dir / "env" / "motion").mkdir(parents=True)
        (pack_dir / "src" / "kimodo").mkdir(parents=True)
        (pack_dir / "kimodo_soma_rp_v1.2").mkdir(parents=True)
        (pack_dir / "kimodo_soma_rp_v1.2" / "dummy.bin").write_bytes(b"x" * 1024)
        r = subprocess.run(
            [
                sys.executable,
                "-P",
                str(REPO / "scripts" / "yunreal.py"),
                "setup",
                "--clean-cache",
                "motion",
                "--cache-root",
                tmp,
            ],
            capture_output=True,
            text=True,
        )
        assert r.returncode == 0, r.stderr
        assert not pack_dir.exists()


def main() -> int:
    test_manifest_and_guardrail()
    test_soma77_retarget_math_and_glb()
    test_clean_cache_temp_root()
    print(json.dumps({"motion_pack_selftest": "ok", "checks": ["manifest+guardrail", "soma77_retarget+glb", "clean_cache"]}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
