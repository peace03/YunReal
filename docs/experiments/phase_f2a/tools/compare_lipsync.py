"""Item 221: quantitative lipsync comparison, A2F-3D bake (reference) vs the phoneme -> viseme fallback.

No motion-capture ground truth exists for these lines, so Audio2Face-3D (a network trained on
captured speech) is the reference and the fallback is scored against it, both played on the SAME
procedural ARKit shapes of the D1-a character:

- lip gap (mm) on our mesh: the face shapes are linear, so gap(w) = gap0 + sum_i w_i * dgap_i with
  dgap_i = mean dy(upper rim) - mean dy(lower rim) of target i (rims and deltas from the
  YR_F2A_DUMP_SHAPES file of yr_coro_facial_tests "[facial-shapes]");
  Pearson r, MAE and the lag (frames, cross-correlation peak within +-6) of the two gap curves;
- bilabial closure: share of /p b m/ phonemes (fallback alignment spans) whose gap at the span
  centre is below 2 mm, for both bakes;
- mouth-channel cosine similarity per voiced frame (speech energy above -35 dB of the peak);
- jawOpen Pearson r.

    python compare_lipsync.py --shapes shapes.bin --a2f a.npy --fallback fb.yfacial.json --spans spans.json
        --wav line.wav [--gap0-mm 0.45]
"""

from __future__ import annotations

import argparse
import json
import struct
import wave

import numpy as np

ARKIT = ["eyeBlinkLeft", "eyeLookDownLeft", "eyeLookInLeft", "eyeLookOutLeft", "eyeLookUpLeft", "eyeSquintLeft",
         "eyeWideLeft", "eyeBlinkRight", "eyeLookDownRight", "eyeLookInRight", "eyeLookOutRight", "eyeLookUpRight",
         "eyeSquintRight", "eyeWideRight", "jawForward", "jawLeft", "jawRight", "jawOpen", "mouthClose", "mouthFunnel",
         "mouthPucker", "mouthLeft", "mouthRight", "mouthSmileLeft", "mouthSmileRight", "mouthFrownLeft",
         "mouthFrownRight", "mouthDimpleLeft", "mouthDimpleRight", "mouthStretchLeft", "mouthStretchRight",
         "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper", "mouthPressLeft", "mouthPressRight",
         "mouthLowerDownLeft", "mouthLowerDownRight", "mouthUpperUpLeft", "mouthUpperUpRight", "browDownLeft",
         "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff", "cheekSquintLeft",
         "cheekSquintRight", "noseSneerLeft", "noseSneerRight", "tongueOut"]
MOUTH = [ARKIT.index(n) for n in ARKIT if n.startswith(("jaw", "mouth")) or n == "cheekPuff"]


def load_shapes(path: str) -> tuple[list[dict[int, np.ndarray]], list[int], list[int]]:
    b = open(path, "rb").read()
    off = 4
    targets = []
    for _ in range(struct.unpack_from("<I", b, 0)[0]):
        n = struct.unpack_from("<I", b, off)[0]
        off += 4
        rec = np.frombuffer(b, np.uint8, 16 * n, off).reshape(n, 16)
        off += 16 * n
        idx = rec[:, :4].copy().view(np.uint32).ravel()
        d = rec[:, 4:].copy().view(np.float32).reshape(n, 3)
        targets.append(dict(zip(idx.tolist(), d)))
    rims = []
    for _ in range(2):
        n = struct.unpack_from("<I", b, off)[0]
        off += 4
        rims.append(list(struct.unpack_from(f"<{n}I", b, off)))
        off += 4 * n
    return targets, rims[0], rims[1]


def gap_basis(targets, upper, lower) -> np.ndarray:
    """dgap per channel, metres (upper rim y - lower rim y)."""
    g = np.zeros(len(ARKIT))
    for c, t in enumerate(targets):
        up = np.mean([t[v][1] if v in t else 0.0 for v in upper])
        lo = np.mean([t[v][1] if v in t else 0.0 for v in lower])
        g[c] = up - lo
    return g


def sample_clip(clip: dict, fps: float, n: int) -> np.ndarray:
    w = np.zeros((n, len(ARKIT)), np.float32)
    t = np.arange(n) / fps
    for tr in clip["tracks"]:
        k = np.array(tr["keys"], np.float64)
        w[:, ARKIT.index(tr["channel"])] = np.interp(t, k[:, 0], k[:, 1])
    return w


def energy_db(wav: str, fps: float, n: int) -> np.ndarray:
    with wave.open(wav, "rb") as f:
        sr = f.getframerate()
        x = np.frombuffer(f.readframes(f.getnframes()), "<i2").astype(np.float32) / 32768.0
    hop = sr / fps
    e = np.array([np.sqrt(np.mean(x[max(0, int(i * hop - hop)): int(i * hop + hop)] ** 2) + 1e-12) if i * hop < len(x) else 1e-6
                  for i in range(n)])
    return 20 * np.log10(e / e.max())


def pearson(a, b) -> float:
    a, b = a - a.mean(), b - b.mean()
    d = np.sqrt((a * a).sum() * (b * b).sum())
    return float((a * b).sum() / d) if d > 0 else 0.0


def compare(args) -> dict:
    targets, upper, lower = load_shapes(args.shapes)
    basis = gap_basis(targets, upper, lower)
    a2f = np.load(args.a2f)
    fps = args.fps
    fb = sample_clip(json.load(open(args.fallback, encoding="utf-8")), fps, len(a2f))
    gap0 = args.gap0_mm / 1000.0
    ga = (gap0 + a2f @ basis) * 1000.0
    gf = (gap0 + fb @ basis) * 1000.0
    lags = range(-6, 7)
    xc = [pearson(ga[max(0, l):len(ga) + min(0, l)], gf[max(0, -l):len(gf) - max(0, l)]) for l in lags]
    spans = json.load(open(args.spans, encoding="utf-8"))
    bil = [s for s in spans if s["viseme"] == "PP"]
    closed = lambda g: [bool(g[min(len(g) - 1, int(round(0.5 * (s["start_s"] + s["end_s"]) * fps)))] < 2.0) for s in bil]
    voiced = energy_db(args.wav, fps, len(a2f)) > -35.0
    ma, mf = a2f[:, MOUTH], fb[:, MOUTH]
    cos = (ma * mf).sum(1) / (np.linalg.norm(ma, axis=1) * np.linalg.norm(mf, axis=1) + 1e-9)
    jaw = ARKIT.index("jawOpen")
    return {
        "frames": int(len(a2f)),
        "gap_r": round(pearson(ga, gf), 3),
        "gap_mae_mm": round(float(np.abs(ga - gf).mean()), 2),
        "gap_mean_mm": {"a2f": round(float(ga.mean()), 2), "fallback": round(float(gf.mean()), 2)},
        "gap_max_mm": {"a2f": round(float(ga.max()), 2), "fallback": round(float(gf.max()), 2)},
        "best_lag_frames": int(list(lags)[int(np.argmax(xc))]),
        "best_lag_r": round(max(xc), 3),
        "bilabials": len(bil),
        "bilabial_closed": {"a2f": float(np.mean(closed(ga))) if bil else None,
                            "fallback": float(np.mean(closed(gf))) if bil else None},
        "mouth_cosine_voiced": round(float(cos[voiced].mean()), 3),
        "jaw_r": round(pearson(a2f[:, jaw], fb[:, jaw]), 3),
        "gap_curves_mm": {"a2f": [round(float(x), 2) for x in ga], "fallback": [round(float(x), 2) for x in gf]},
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--shapes", required=True)
    ap.add_argument("--a2f", required=True)
    ap.add_argument("--fallback", required=True)
    ap.add_argument("--spans", required=True)
    ap.add_argument("--wav", required=True)
    ap.add_argument("--fps", type=float, default=30.0)
    ap.add_argument("--gap0-mm", type=float, default=0.45)
    ap.add_argument("--out")
    r = compare(ap.parse_args())
    print(json.dumps({k: v for k, v in r.items() if k != "gap_curves_mm"}))
    a = ap.parse_args()
    if a.out:
        json.dump(r, open(a.out, "w", encoding="utf-8", newline="\n"), indent=1)


if __name__ == "__main__":
    main()
