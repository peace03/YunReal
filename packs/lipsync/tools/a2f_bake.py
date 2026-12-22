"""pack:lipsync — offline Audio2Face-3D bake (v2.3 Mark or v3.0): WAV -> 52 ARKit weights -> *.yfacial.json.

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

5. mouthClose retarget (item 225): lip opening measured on the source geometry -> ARKit convention
   mouthClose = jawOpen - opening (--raw-mouth-close keeps the solver's value).

v3.0 (item 225, --model v3.0, gated repo nvidia/Audio2Face-3D-v3.0) is a 2-step diffusion network
with a recurrent state. It replaces steps 1-2 only:

- 1 s windows (16000 samples) every 0.5 s, the first one starting 1 s before the audio; each run
  predicts 60 frames at 60 fps, of which the centre 30 (15..44) are kept; `output_latents` (GRU
  state) feeds the next window, so windows run in order (batch 1);
- inputs: one-hot identity (Claire / James / Mark), 10 explicit emotions for the 30 kept frames,
  Gaussian noise [3, 60, 88831], drawn once per bake from --seed (the SDK's "constant noise");
- output: vertex displacements in cm (skin 72006, tongue, jaw, eyes); skin goes through the same
  animator / blendshape solve as v2.3 with dt = 1/60 (every second frame is kept at --fps 30).

--emotion-auto (nvidia/Audio2Emotion-v2.2, own license: only together with Audio2Face, not for
emotion recognition) estimates the explicit emotions over time and feeds them to the A2F network.

The weights (nvidia/Audio2Face-3D-*, NVIDIA Open Model License) stay in the local model
cache; nothing of them is written into the repository. Outputs: the clip, optionally the raw
per-frame weights (.npy) and a JSON report (timings, peak VRAM delta, provider).

    python packs/lipsync/tools/a2f_bake.py --wav line.wav --out line.a2f.yfacial.json \
        [--model v2.3|v3.0] [--identity Mark] [--emotion joy=0.6 | --emotion-auto] [--provider dml|cpu] [--frames-npy w.npy] [--report r.json]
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
from scipy.spatial import cKDTree

ARKIT = ["eyeBlinkLeft", "eyeLookDownLeft", "eyeLookInLeft", "eyeLookOutLeft", "eyeLookUpLeft", "eyeSquintLeft",
         "eyeWideLeft", "eyeBlinkRight", "eyeLookDownRight", "eyeLookInRight", "eyeLookOutRight", "eyeLookUpRight",
         "eyeSquintRight", "eyeWideRight", "jawForward", "jawLeft", "jawRight", "jawOpen", "mouthClose", "mouthFunnel",
         "mouthPucker", "mouthLeft", "mouthRight", "mouthSmileLeft", "mouthSmileRight", "mouthFrownLeft",
         "mouthFrownRight", "mouthDimpleLeft", "mouthDimpleRight", "mouthStretchLeft", "mouthStretchRight",
         "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper", "mouthPressLeft", "mouthPressRight",
         "mouthLowerDownLeft", "mouthLowerDownRight", "mouthUpperUpLeft", "mouthUpperUpRight", "browDownLeft",
         "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff", "cheekSquintLeft",
         "cheekSquintRight", "noseSneerLeft", "noseSneerRight", "tongueOut"]

MODEL_ROOT = os.environ.get("YR_MODEL_CACHE") or os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "models")
MODEL_DIRS = {"v2.3": "a2f3d_v2.3_mark", "v3.0": "a2f3d_v3.0"}
A2E_DIR = os.path.join(MODEL_ROOT, "a2e_v2.2")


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


def load_json(*p):
    with open(os.path.join(*p), encoding="utf-8") as f:
        return json.load(f)


def make_session(path: str, provider: str):
    import onnxruntime as ort

    providers = ["DmlExecutionProvider", "CPUExecutionProvider"] if provider == "dml" else ["CPUExecutionProvider"]
    so = ort.SessionOptions()
    so.log_severity_level = 3
    t0 = time.perf_counter()
    sess = ort.InferenceSession(path, so, providers=providers)
    return sess, (time.perf_counter() - t0) * 1e3


def explicit_emotions(args, names: list[str], a16: np.ndarray, times: np.ndarray, rep: dict) -> np.ndarray:
    """[len(times), len(names)]: constant --emotion values or the Audio2Emotion track."""
    out = np.zeros((len(times), len(names)), np.float32)
    if args.emotion_auto:
        return auto_emotions(args, names, a16, times, rep)
    for kv in args.emotion:
        k, v = kv.split("=")
        out[:, names.index(k)] = float(v)
    return out


def auto_emotions(args, names: list[str], a16: np.ndarray, times: np.ndarray, rep: dict) -> np.ndarray:
    """Audio2Emotion-v2.2 -> A2F explicit emotions: softmax over 6 classes per step (3.75 s
    window centred on it, zero padded), neutral dropped, then the live blend, the transition smoothing and the
    strength of model_config.json at 30 Hz, starting from neutral."""
    pc = load_json(A2E_DIR, "model_config.json")["post_processing_config"]
    classes = load_json(A2E_DIR, "network_info.json")["emotions"]
    sess, load_ms = make_session(os.path.join(A2E_DIR, "network.onnx"), args.provider)
    t0 = time.perf_counter()
    blen, step = 60000, 1.0 / 30.0
    ticks = np.arange(0, len(a16) / 16000.0 + step, step)
    pad = np.concatenate([np.zeros(blen // 2, np.float32), a16, np.zeros(blen, np.float32)])
    inp = sess.get_inputs()[0].name
    track = np.zeros((len(ticks), len(names)), np.float32)
    live, prev = np.zeros(len(names), np.float32), np.zeros(len(names), np.float32)
    k = float(pc["live_blend_coef"])
    w = min(float(pc["fixed_dt"]) / max(float(pc["transition_smoothing"]), 1e-3), 1.0)
    prob = None
    for i, t in enumerate(ticks):
        if i % 6 == 0:  # inference at 5 Hz
            s = int(round(t * 16000))
            logits = np.asarray(sess.run(None, {inp: pad[None, s:s + blen]})[0]).reshape(-1) * float(pc["emotion_contrast"])
            prob = np.exp(logits - logits.max())
            prob /= prob.sum()
        cur = np.zeros(len(names), np.float32)
        for c, name in enumerate(classes):
            j = pc["emotion_correspondence"][name]
            if j >= 0:
                cur[j] = prob[c]
        live = (1.0 - k) * cur + k * live
        prev = w * live + (1.0 - w) * prev if i else live
        track[i] = prev * float(pc["emotion_strength"])
    rep["a2e"] = {"session_ms": load_ms, "infer_ms": (time.perf_counter() - t0) * 1e3,
                  "mean": {n: round(float(v), 3) for n, v in zip(names, track.mean(0)) if v > 0.01}}
    return np.stack([np.interp(times, ticks, track[:, c]) for c in range(len(names))], 1).astype(np.float32)


def infer_v23(args, a16: np.ndarray, cols: np.ndarray, rep: dict) -> tuple[np.ndarray, float]:
    md = args.model_dir
    info, cfg = load_json(md, "network_info.json"), load_json(md, "model_config.json")["config"]
    data = np.load(os.path.join(md, "model_data.npz"))
    emo = np.load(os.path.join(md, "implicit_emo_db.npz"))
    fps = float(args.fps)
    blen, bofs = info["audio_params"]["buffer_len"], info["audio_params"]["buffer_ofs"]
    n_frames = int(np.ceil(len(a16) / 16000.0 * fps)) + 1
    pad = np.concatenate([np.zeros(bofs, np.float32), a16, np.zeros(blen, np.float32)])
    win = np.stack([pad[int(round(k * 16000.0 / fps)): int(round(k * 16000.0 / fps)) + blen] for k in range(n_frames)])
    win = (win * float(cfg["input_strength"]))[:, None, :].astype(np.float32)
    # emotion input: implicit (source shot / frame) + explicit
    names = [n.decode() for n in emo["emo_spec_names"]]
    row = int(emo["emo_spec_start"][names.index(cfg["source_shot"])]) + int(cfg["source_frame"])
    explicit = explicit_emotions(args, info["params"]["explicit_emotions"], a16, np.arange(n_frames) / fps, rep)
    emotion = np.concatenate([np.repeat(emo["emo_db"][row][None], n_frames, 0), explicit], 1).astype(np.float32)[:, None, :]
    sess, rep["session_ms"] = make_session(os.path.join(md, "network.onnx"), args.provider)
    rep["providers_active"] = sess.get_providers()
    t0 = time.perf_counter()
    out = [sess.run(["result"], {"input": win[b:b + args.batch], "emotion": emotion[b:b + args.batch]})[0][:, 0, :]
           for b in range(0, n_frames, args.batch)]
    rep["infer_ms"] = (time.perf_counter() - t0) * 1e3
    nsk = info["params"]["num_shapes_skin"]
    shapes = data["shapes_matrix_skin"].reshape(nsk, -1)[:, cols]
    return np.concatenate(out)[:, :nsk] @ shapes, fps


def infer_v30(args, a16: np.ndarray, cols: np.ndarray, rep: dict) -> tuple[np.ndarray, float]:
    md = args.model_dir
    info, cfg = load_json(md, "network_info.json"), load_json(md, f"model_config_{args.identity}.json")["config"]
    p, ap = info["params"], info["audio_params"]
    left, centre = p["num_frames_left_truncate"], p["num_frames_center"]
    total = left + centre + p["num_frames_right_truncate"]
    blen = ap["buffer_len"]
    fps = total * ap["samplerate"] / blen
    stride, offset = blen * centre // total, blen * left // total
    n_out = int(np.ceil(len(a16) / ap["samplerate"] * fps)) + 1
    runs = int(np.ceil((n_out * ap["samplerate"] / fps + ap["padding_left"] - offset) / stride))
    pad = np.concatenate([np.zeros(ap["padding_left"], np.float32), a16 * float(cfg["input_strength"]),
                          np.zeros(blen + stride, np.float32)])
    frame_t = np.array([(-ap["padding_left"] + r * stride + offset) / ap["samplerate"] + np.arange(centre) / fps
                        for r in range(runs)])
    emotion = explicit_emotions(args, p["emotions"], a16, np.maximum(frame_t.ravel(), 0.0), rep).reshape(runs, centre, -1)
    identity = np.zeros((1, len(p["identities"])), np.float32)
    identity[0, p["identities"].index(args.identity)] = 1.0
    size = p["skin_size"] + p["tongue_size"] + p["jaw_size"] + p["eyes_size"]
    noise = np.random.default_rng(args.seed).standard_normal((1, p["num_diffusion_steps"] + 1, total, size), np.float32)
    state = np.zeros((p["num_diffusion_steps"], p["num_gru_layers"], 1, p["gru_latent_dim"]), np.float32)
    sess, rep["session_ms"] = make_session(os.path.join(md, "network.onnx"), args.provider)
    rep["providers_active"] = sess.get_providers()
    t0 = time.perf_counter()
    disp, keep, per_run = [], [], []
    for r in range(runs):
        t1 = time.perf_counter()
        pred, state = sess.run(["prediction", "output_latents"], {
            "window": pad[None, r * stride:r * stride + blen].astype(np.float32), "identity": identity,
            "emotion": emotion[r:r + 1], "input_latents": state, "noise": noise})
        disp.append(pred[0, left:left + centre][:, cols])
        keep.append(frame_t[r] > -0.25 / fps)
        per_run.append((time.perf_counter() - t1) * 1e3)
    rep["infer_ms"] = (time.perf_counter() - t0) * 1e3
    rep["window_ms_p50"] = float(np.median(per_run))
    rep["windows"] = runs
    return np.concatenate(disp)[np.concatenate(keep)][:n_out], fps


def lip_opening(jaw_open: np.ndarray, neutral: np.ndarray, geo: np.ndarray) -> tuple[np.ndarray, dict]:
    """Lip opening of the source face per frame in units of its own jawOpen = 1 opening (0 = the
    neutral, closed mouth). Lip pairs = vertices within 3.5 mm in the neutral pose that jawOpen
    pulls apart by more than 12 mm. All arrays cover the solver's mask vertices, in cm."""
    n, jaw = neutral.reshape(-1, 3), jaw_open.reshape(-1, 3)
    pr = cKDTree(n).query_pairs(0.35, output_type="ndarray")
    dy = jaw[pr[:, 0], 1] - jaw[pr[:, 1], 1]
    keep = np.abs(dy) > 1.2
    pr, dy = pr[keep], dy[keep]
    if len(pr) == 0:
        raise SystemExit("lip pairs not found on the A2F face")
    up, lo = np.where(dy > 0, pr[:, 0], pr[:, 1]), np.where(dy > 0, pr[:, 1], pr[:, 0])
    y = geo.reshape(len(geo), -1, 3)[:, :, 1]
    gap = (y[:, up] - y[:, lo]).mean(1)
    rest, full = float((n[up, 1] - n[lo, 1]).mean()), float(np.abs(dy).mean())
    return (gap - rest) / full, {"pairs": int(len(pr)), "neutral_gap_mm": rest * 10, "jaw_open_gap_mm": full * 10}


def bake(args) -> dict:
    md, v3 = args.model_dir, args.model == "v3.0"
    who = f"_{args.identity}" if v3 else ""
    cfg = load_json(md, f"model_config{who}.json")["config"]
    bsc = load_json(md, f"bs_skin_config{who}.json")["blendshape_params"]
    data = np.load(os.path.join(md, f"model_data{who}.npz"))
    bs = np.load(os.path.join(md, f"bs_skin{who}.npz"))
    mean_full = data["neutral_skin" if v3 else "shapes_mean_skin"]
    mask_v = bs["frontalMask"].astype(np.int64)
    cols = (mask_v[:, None] * 3 + np.arange(3)[None, :]).ravel()
    pcm, sr = read_wav(args.wav)
    a16 = resample_poly(pcm, 16000, sr).astype(np.float32) if sr != 16000 else pcm.astype(np.float32)
    rep = {"wav": os.path.basename(args.wav), "model": args.model, "audio_s": len(pcm) / sr, "provider": args.provider,
           "emotion": {k.split("=")[0]: float(k.split("=")[1]) for k in args.emotion}}

    # 1) network -> skin displacement of the solver's mask vertices per network frame
    with VramSampler() as vram:
        disp, net_fps = (infer_v30 if v3 else infer_v23)(args, a16, cols, rep)
        time.sleep(0.15)  # let the sampler see the post-inference level
    rep["vram_base_mb"] = vram.base
    rep["vram_peak_mb"] = vram.peak
    rep["vram_delta_mb"] = vram.peak - vram.base if vram.base >= 0 else -1
    dt = 1.0 / net_fps

    # 2) skin animator on the frontal mask vertices
    t0 = time.perf_counter()
    mean = mean_full.reshape(-1)[cols]
    eye_close = data["eye_close_pose_delta"].reshape(-1)[cols]
    lip_open = data["lip_open_pose_delta"].reshape(-1)[cols]
    pose = float(cfg["skin_strength"]) * disp
    pose += eye_close[None, :] * (-float(cfg["eyelid_open_offset"])) + lip_open[None, :] * float(cfg["lip_open_offset"])
    y_all = mean_full[:, 1]
    yn = (mean_full[mask_v, 1] - y_all.min()) / (y_all.max() - y_all.min())
    m = 1.0 / (1.0 + np.exp(-(float(cfg["face_mask_level"]) - yn) / float(cfg["face_mask_softness"])))
    m = np.repeat(m, 3)[None, :]
    upper = smooth(pose, float(cfg["upper_face_smoothing"]), dt)
    lower = smooth(pose, float(cfg["lower_face_smoothing"]), dt)
    geo = mean[None, :] + upper * float(cfg["upper_face_strength"]) * (1 - m) + lower * float(cfg["lower_face_strength"]) * m

    step = net_fps / float(args.fps)
    if abs(step - round(step)) > 1e-6:
        raise SystemExit(f"--fps must divide the network rate {net_fps:g}")
    geo = geo[::int(round(step))]
    n_frames = len(geo)
    rep["frames"], rep["fps"], rep["network_fps"] = n_frames, float(args.fps), net_fps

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
    # 4) mouthClose retarget. On the NVIDIA face mouthClose hardly changes the lip gap; the ARKit shape
    # (and the engine's) cancels jawOpen. Taken as is, the lips of an ARKit face pass through each other.
    # So it is set from the measured opening of the source face: opening = jawOpen - mouthClose.
    jaw, close = ARKIT.index("jawOpen"), ARKIT.index("mouthClose")
    opening, rep["lips"] = lip_opening(bs["jawOpen"].reshape(-1)[cols], neutral_full.reshape(-1)[cols], geo)
    rep["lips"]["opening"] = [round(float(x), 4) for x in opening]
    rep["lips"]["raw_mouth_close_mean"] = float(weights[:, close].mean())
    if not args.raw_mouth_close:
        weights[:, close] = np.clip(weights[:, jaw] - opening, 0.0, weights[:, jaw])
    rep["solve_ms"] = (time.perf_counter() - t0) * 1e3
    rep["scale_factor"] = float(s)
    rep["ms_per_audio_s"] = (rep["infer_ms"] + rep["solve_ms"]) / rep["audio_s"]
    return {"weights": weights, "report": rep}


def to_clip(weights: np.ndarray, fps: float, name: str, source: str, audio: str, emotions: dict, tol=0.01, min_value=0.01) -> dict:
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
    return {"version": 1, "name": name, "source": source, "interp": "linear", "duration_s": (n - 1) / fps,
            "fps": fps, "audio": audio,
            "emotions": [{"t": 0.0, "emotion": k, "strength": v} for k, v in emotions.items()], "tracks": tracks}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--wav", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--model", choices=sorted(MODEL_DIRS), default="v2.3")
    ap.add_argument("--model-dir", help="default: the model's folder in the local cache")
    ap.add_argument("--identity", choices=["Claire", "James", "Mark"], default="Mark", help="v3.0 only")
    ap.add_argument("--seed", type=int, default=0, help="v3.0 diffusion noise")
    ap.add_argument("--emotion-auto", action="store_true", help="explicit emotions from Audio2Emotion-v2.2 (A2F input only)")
    ap.add_argument("--emotion", action="append", default=[], help="explicit emotion name=value (A2F names: joy, anger, ...)")
    ap.add_argument("--raw-mouth-close", action="store_true", help="keep the solver's mouthClose (NVIDIA face convention)")
    ap.add_argument("--provider", choices=["dml", "cpu"], default="dml")
    ap.add_argument("--batch", type=int, default=32)
    ap.add_argument("--fps", type=float, default=30.0)
    ap.add_argument("--frames-npy")
    ap.add_argument("--report")
    args = ap.parse_args()
    args.model_dir = args.model_dir or os.path.join(MODEL_ROOT, MODEL_DIRS[args.model])
    if args.emotion_auto and args.emotion:
        ap.error("--emotion and --emotion-auto exclude each other")
    if args.emotion_auto and not os.path.isfile(os.path.join(A2E_DIR, "network.onnx")):
        raise SystemExit(f"Audio2Emotion model not found in {A2E_DIR} (see packs/lipsync/README.md: local cache only)")
    if not os.path.isfile(os.path.join(args.model_dir, "network.onnx")):
        raise SystemExit(f"A2F model not found in {args.model_dir} (see packs/lipsync/README.md: local cache only)")
    r = bake(args)
    out_dir = os.path.dirname(os.path.abspath(args.out))
    clip = to_clip(r["weights"], args.fps, os.path.basename(args.out).split(".")[0],
                   "a2f3d-v2.3-mark" if args.model == "v2.3" else f"a2f3d-v3.0-{args.identity.lower()}",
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
