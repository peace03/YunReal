"""pack:lipsync — offline Audio2Face-3D v2.3 (Mark) bake: WAV -> 52 ARKit weights -> *.yfacial.json.

Item 221 (Phase F2-a). Own Python re-implementation of the NVIDIA Audio2Face-3D SDK regression
pipeline (MIT, github.com/NVIDIA/Audio2Face-3D-SDK @ 1ca0f02, read for reference, no code copied):

1. audio -> 16 kHz mono; per output frame (30 fps) an 8320-sample window centred on the frame time
   (buffer_ofs 4160, zero padded) x input_strength;
2. network.onnx (input [B,1,8320], emotion [B,1,26] = 16 implicit values of the emotion database
   shot "g2a_neutral" frame 33 + 10 explicit emotions) -> result [B,1,301]: 272 skin PCA
   coefficients (+ tongue / jaw / eyes, unused here);
3. skin animator: pose = skin_strength * (coefs @ shapes_matrix) + eye_close_delta * (-eyelid_open_offset)
   + lip_open_delta * lip_open_offset; two-stage exponential smoothing of the upper and lower face
   (alpha = 1 - 0.5^(dt / smoothing)); out = mean + upper * upper_strength * (1 - m) + lower *
   lower_strength * m with the soft face mask m(y);
4. blendshape solve on the frontal mask vertices: min |D x - (out - neutral)|^2 + regularisers
   (L1^2 * 0.25 s * ones, L2 * 10 s * I, temporal * 100 s * I (+ prev), symmetry * 10 s * S^T S),
   0 <= x <= 1 by bounded-variable least squares, s = (bbox diagonal / template size)^2;
   weights * multipliers + offsets (bs_skin_config.json).

The weights (nvidia/Audio2Face-3D-v2.3-Mark, NVIDIA Open Model License) stay in the local model
cache; nothing of them is written into the repository. Outputs: the clip, optionally the raw
per-frame weights (.npy) and a JSON report (timings, peak VRAM delta, provider).

    python packs/lipsync/tools/a2f_bake.py --wav line.wav --out line.a2f.yfacial.json \
        [--emotion joy=0.6] [--provider dml|cpu] [--frames-npy w.npy] [--report r.json]
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import threading
import time
import wave

import numpy as np
from scipy.optimize import lsq_linear
from scipy.signal import resample_poly

ARKIT = ["eyeBlinkLeft", "eyeLookDownLeft", "eyeLookInLeft", "eyeLookOutLeft", "eyeLookUpLeft", "eyeSquintLeft",
         "eyeWideLeft", "eyeBlinkRight", "eyeLookDownRight", "eyeLookInRight", "eyeLookOutRight", "eyeLookUpRight",
         "eyeSquintRight", "eyeWideRight", "jawForward", "jawLeft", "jawRight", "jawOpen", "mouthClose", "mouthFunnel",
         "mouthPucker", "mouthLeft", "mouthRight", "mouthSmileLeft", "mouthSmileRight", "mouthFrownLeft",
         "mouthFrownRight", "mouthDimpleLeft", "mouthDimpleRight", "mouthStretchLeft", "mouthStretchRight",
         "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper", "mouthPressLeft", "mouthPressRight",
         "mouthLowerDownLeft", "mouthLowerDownRight", "mouthUpperUpLeft", "mouthUpperUpRight", "browDownLeft",
         "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff", "cheekSquintLeft",
         "cheekSquintRight", "noseSneerLeft", "noseSneerRight", "tongueOut"]

DEFAULT_MODEL = os.path.join(os.environ.get("YR_MODEL_CACHE") or os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "models"),
                             "a2f3d_v2.3_mark")


def read_wav(path: str) -> tuple[np.ndarray, int]:
    with wave.open(path, "rb") as w:
        sr, ch, sw, n = w.getframerate(), w.getnchannels(), w.getsampwidth(), w.getnframes()
        raw = w.readframes(n)
    if sw == 2:
        x = np.frombuffer(raw, "<i2").astype(np.float32) / 32768.0
    elif sw == 4:
        x = np.frombuffer(raw, "<i4").astype(np.float32) / 2147483648.0
    else:
        raise SystemExit(f"unsupported sample width {sw}")
    return x.reshape(-1, ch).mean(1), sr


class VramSampler:
    """Peak GPU memory (nvidia-smi, whole device) while the bake runs; delta to the idle level."""

    def __init__(self):
        self.base = self._read()
        self.peak = self.base
        self._stop = False
        self._t = threading.Thread(target=self._run, daemon=True)

    @staticmethod
    def _read() -> int:
        try:
            out = subprocess.run(["nvidia-smi", "--query-gpu=memory.used", "--format=csv,noheader,nounits"],
                                 capture_output=True, text=True, timeout=5).stdout
            return int(out.strip().splitlines()[0])
        except Exception:  # noqa: BLE001 - no NVIDIA driver: report -1
            return -1

    def _run(self):
        while not self._stop:
            self.peak = max(self.peak, self._read())
            time.sleep(0.05)

    def __enter__(self):
        self._t.start()
        return self

    def __exit__(self, *a):
        self._stop = True
        self._t.join()


def smooth(frames: np.ndarray, smoothing: float, dt: float) -> np.ndarray:
    """SDK Interpolator: degree-2 cascade of exponential filters, stages start at the first frame."""
    if smoothing <= 0:
        return frames
    alpha = 1.0 - 0.5 ** (dt / smoothing)
    s1 = frames[0].copy()
    s2 = frames[0].copy()
    out = np.empty_like(frames)
    for i, f in enumerate(frames):
        s1 += (f - s1) * alpha
        s2 += (s1 - s2) * alpha
        out[i] = s2
    return out


def bake(args) -> dict:
    import onnxruntime as ort

    md = args.model_dir
    info = json.load(open(os.path.join(md, "network_info.json")))
    cfg = json.load(open(os.path.join(md, "model_config.json")))["config"]
    bsc = json.load(open(os.path.join(md, "bs_skin_config.json")))["blendshape_params"]
    data = np.load(os.path.join(md, "model_data.npz"))
    bs = np.load(os.path.join(md, "bs_skin.npz"))
    emo = np.load(os.path.join(md, "implicit_emo_db.npz"))
    fps = float(args.fps)
    dt = 1.0 / fps

    # 1) audio windows
    pcm, sr = read_wav(args.wav)
    a16 = resample_poly(pcm, 16000, sr).astype(np.float32) if sr != 16000 else pcm.astype(np.float32)
    blen, bofs = info["audio_params"]["buffer_len"], info["audio_params"]["buffer_ofs"]
    n_frames = int(np.ceil(len(a16) / 16000.0 * fps)) + 1
    pad = np.concatenate([np.zeros(bofs, np.float32), a16, np.zeros(blen, np.float32)])
    win = np.stack([pad[int(round(k * 16000.0 / fps)): int(round(k * 16000.0 / fps)) + blen] for k in range(n_frames)])
    win = (win * float(cfg["input_strength"]))[:, None, :].astype(np.float32)

    # emotion input: implicit (source shot / frame) + explicit
    names = [n.decode() for n in emo["emo_spec_names"]]
    row = int(emo["emo_spec_start"][names.index(cfg["source_shot"])]) + int(cfg["source_frame"])
    explicit = np.zeros(len(info["params"]["explicit_emotions"]), np.float32)
    for kv in args.emotion:
        k, v = kv.split("=")
        explicit[info["params"]["explicit_emotions"].index(k)] = float(v)
    emotion = np.concatenate([emo["emo_db"][row], explicit]).astype(np.float32)[None, None, :]

    providers = ["DmlExecutionProvider", "CPUExecutionProvider"] if args.provider == "dml" else ["CPUExecutionProvider"]
    rep = {"wav": os.path.basename(args.wav), "audio_s": len(pcm) / sr, "frames": n_frames, "fps": fps,
           "provider": args.provider, "emotion": {k.split("=")[0]: float(k.split("=")[1]) for k in args.emotion}}
    with VramSampler() as vram:
        t0 = time.perf_counter()
        sess = ort.InferenceSession(os.path.join(md, "network.onnx"), providers=providers)
        rep["session_ms"] = (time.perf_counter() - t0) * 1e3
        rep["providers_active"] = sess.get_providers()
        t0 = time.perf_counter()
        out = []
        for b in range(0, n_frames, args.batch):
            w = win[b:b + args.batch]
            out.append(sess.run(["result"], {"input": w, "emotion": np.repeat(emotion, len(w), 0)})[0][:, 0, :])
        result = np.concatenate(out)
        rep["infer_ms"] = (time.perf_counter() - t0) * 1e3
        time.sleep(0.15)  # let the sampler see the post-inference level
    rep["vram_base_mb"] = vram.base
    rep["vram_peak_mb"] = vram.peak
    rep["vram_delta_mb"] = vram.peak - vram.base if vram.base >= 0 else -1

    # 2) skin animator on the frontal mask vertices
    t0 = time.perf_counter()
    nsk = info["params"]["num_shapes_skin"]
    mask_v = bs["frontalMask"].astype(np.int64)
    cols = (mask_v[:, None] * 3 + np.arange(3)[None, :]).ravel()
    shapes = data["shapes_matrix_skin"].reshape(nsk, -1)[:, cols]
    mean = data["shapes_mean_skin"].reshape(-1)[cols]
    eye_close = data["eye_close_pose_delta"].reshape(-1)[cols]
    lip_open = data["lip_open_pose_delta"].reshape(-1)[cols]
    pose = float(cfg["skin_strength"]) * (result[:, :nsk] @ shapes)
    pose += eye_close[None, :] * (-float(cfg["eyelid_open_offset"])) + lip_open[None, :] * float(cfg["lip_open_offset"])
    y_all = data["shapes_mean_skin"][:, 1]
    yn = (data["shapes_mean_skin"][mask_v, 1] - y_all.min()) / (y_all.max() - y_all.min())
    m = 1.0 / (1.0 + np.exp(-(float(cfg["face_mask_level"]) - yn) / float(cfg["face_mask_softness"])))
    m = np.repeat(m, 3)[None, :]
    upper = smooth(pose, float(cfg["upper_face_smoothing"]), dt)
    lower = smooth(pose, float(cfg["lower_face_smoothing"]), dt)
    geo = mean[None, :] + upper * float(cfg["upper_face_strength"]) * (1 - m) + lower * float(cfg["lower_face_strength"]) * m

    # 3) blendshape solve (BVLS per frame, temporal term against the previous solution)
    pose_names = [n.decode() for n in bs["poseNames"]][1:]
    active = [i for i, a in enumerate(bsc["bsSolveActivePoses"]) if a]
    D = np.stack([bs[pose_names[i]].reshape(-1)[cols] for i in active], 1).astype(np.float64)
    neutral_full = bs["neutral"]
    s = (np.linalg.norm(neutral_full.max(0) - neutral_full.min(0)) / float(bsc["templateBBSize"])) ** 2
    na = len(active)
    sym = [bsc["bsSolveSymmetryPoses"][i] for i in active]
    pairs = [(a, b) for a in range(na) for b in range(a + 1, na) if sym[a] >= 0 and sym[a] == sym[b]]
    S = np.zeros((len(pairs), na))
    for r, (a, b) in enumerate(pairs):
        S[r, a], S[r, b] = 1.0, -1.0
    L1, L2, T, Y = (float(bsc[k]) for k in ("strengthL1regularization", "strengthL2regularization",
                                              "strengthTemporalSmoothing", "strengthSymmetry"))
    A = D.T @ D + L1 * L1 * 0.25 * s * np.ones((na, na)) + L2 * 10 * s * np.eye(na) + T * 100 * s * np.eye(na) + Y * 10 * s * S.T @ S
    L = np.linalg.cholesky(A)
    target = geo - neutral_full.reshape(-1)[cols][None, :]
    ATb = target @ D
    prev = np.zeros(na)
    weights = np.zeros((n_frames, len(ARKIT)), np.float32)
    mult, offs = np.array(bsc["bsWeightMultipliers"]), np.array(bsc["bsWeightOffsets"])
    for f in range(n_frames):
        b = ATb[f] + T * s * prev
        # 0.5 x^T A x - b^T x  ==  0.5 |L^T x - L^{-1} b|^2 + const
        sol = lsq_linear(L.T, np.linalg.solve(L, b), bounds=(0.0, 1.0), method="bvls")
        prev = sol.x
        w = np.zeros(len(pose_names))
        w[active] = sol.x
        w = w * mult + offs
        weights[f] = [w[pose_names.index(n)] for n in ARKIT]
    rep["solve_ms"] = (time.perf_counter() - t0) * 1e3
    rep["scale_factor"] = float(s)
    rep["ms_per_audio_s"] = (rep["infer_ms"] + rep["solve_ms"]) / rep["audio_s"]
    return {"weights": weights, "report": rep}


def to_clip(weights: np.ndarray, fps: float, name: str, audio: str, emotions: dict, tol=0.01, min_value=0.01) -> dict:
    """Greedy key reduction (same rule as yr::facial::clip_from_frames)."""
    n = len(weights)
    q = np.round(weights / 0.001) * 0.001
    tracks = []
    for c, ch in enumerate(ARKIT):
        v = q[:, c]
        if np.abs(weights[:, c]).max() < min_value:
            continue
        keys = [[0.0, float(v[0])]]
        start = 0
        while start + 1 < n:
            end = start + 1
            for cand in range(start + 2, n):
                a = (np.arange(start + 1, cand) - start) / (cand - start)
                if np.any(np.abs(v[start] + (v[cand] - v[start]) * a - v[start + 1:cand]) > tol):
                    break
                end = cand
            keys.append([round(end / fps, 4), float(v[end])])
            start = end
        tracks.append({"channel": ch, "keys": [[float(t), round(x, 3)] for t, x in keys]})
    return {"version": 1, "name": name, "source": "a2f3d-v2.3-mark", "interp": "linear", "duration_s": (n - 1) / fps,
            "fps": fps, "audio": audio,
            "emotions": [{"t": 0.0, "emotion": k, "strength": v} for k, v in emotions.items()], "tracks": tracks}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--wav", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--model-dir", default=DEFAULT_MODEL)
    ap.add_argument("--emotion", action="append", default=[], help="explicit emotion name=value (A2F names: joy, anger, ...)")
    ap.add_argument("--provider", choices=["dml", "cpu"], default="dml")
    ap.add_argument("--batch", type=int, default=32)
    ap.add_argument("--fps", type=float, default=30.0)
    ap.add_argument("--frames-npy")
    ap.add_argument("--report")
    args = ap.parse_args()
    if not os.path.isfile(os.path.join(args.model_dir, "network.onnx")):
        raise SystemExit(f"A2F model not found in {args.model_dir} (see packs/lipsync/README.md: local cache only)")
    r = bake(args)
    out_dir = os.path.dirname(os.path.abspath(args.out))
    clip = to_clip(r["weights"], args.fps, os.path.basename(args.out).split(".")[0],
                   os.path.relpath(os.path.abspath(args.wav), out_dir).replace("\\", "/"), r["report"]["emotion"])
    with open(args.out, "w", encoding="utf-8", newline="\n") as f:
        json.dump(clip, f, separators=(",", ":"))
    if args.frames_npy:
        np.save(args.frames_npy, r["weights"])
    r["report"]["keys"] = sum(len(t["keys"]) for t in clip["tracks"])
    r["report"]["tracks"] = len(clip["tracks"])
    if args.report:
        with open(args.report, "w", encoding="utf-8", newline="\n") as f:
            json.dump(r["report"], f, indent=1)
    print(json.dumps(r["report"]))


if __name__ == "__main__":
    main()
