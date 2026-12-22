"""Item 231 shared: cached full-mesh network output (GPU once), then any solver variant on the CPU."""
import argparse, json, os, sys
import numpy as np
REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
TMP = os.environ["YR_F25B_WORK"]  # work folder: models/, w/, cap/ ... (deleted afterwards)
os.makedirs(TMP, exist_ok=True)
os.chdir(TMP)
SHOTS = os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_f2b_shots")
os.environ["YR_MODEL_CACHE"] = os.path.join(TMP, "models")
sys.path.insert(0, os.path.join(REPO, "packs", "lipsync", "tools"))
import a2f_bake as A
LINES = {"l1_neutral": [], "l2_joy": ["joy=0.8"], "l3_fear": ["fear=0.7"]}
def args(line, model, **kw):
    d = dict(wav=os.path.join(SHOTS, line + ".wav"), model=model, model_dir=os.path.join(A.MODEL_ROOT, A.MODEL_DIRS[model]),
             identity="Mark", seed=0, emotion_auto=False, emotion=LINES[line], mouth_close="retarget", gap_basis=None,
             solve_rate="clip", lower_face_strength=None, provider="cpu", batch=32, fps=30.0)
    d.update(kw); return argparse.Namespace(**d)
def files(model):
    d, w = os.path.join(A.MODEL_ROOT, A.MODEL_DIRS[model]), "_Mark" if model == "v3.0" else ""
    data = np.load(os.path.join(d, f"model_data{w}.npz")); bs = np.load(os.path.join(d, f"bs_skin{w}.npz"))
    cfg = A.load_json(d, f"model_config{w}.json")["config"]
    return data, bs, cfg, data["neutral_skin" if model == "v3.0" else "shapes_mean_skin"]
_real = {"v2.3": A.infer_v23, "v3.0": A.infer_v30}
def full(line, model, fps=30.0):
    f = os.path.join(TMP, "net", f"{line}.{model}.{int(fps)}.npy")
    if not os.path.exists(f):
        os.makedirs(os.path.dirname(f), exist_ok=True)
        a = args(line, model, fps=fps); pcm, sr = A.read_wav(a.wav)
        a16 = A.resample_poly(pcm, 16000, sr).astype(np.float32)
        d, nf = _real[model](a, a16, slice(None), {})
        np.save(f, d.astype(np.float32)); 
    return np.load(f, mmap_mode="r"), (60.0 if model == "v3.0" else fps)
class NoVram:
    base = peak = -1
    def __enter__(s): return s
    def __exit__(s, *a): pass
def variant(line, model, **kw):
    a = args(line, model, **kw)
    def cached(args_, a16, cols, rep):
        d, f = full(line, model, a.fps if model == "v2.3" else 30.0); rep["infer_ms"] = 0.0
        return np.array(d[:, cols]), f
    A.infer_v23 = A.infer_v30 = cached; A.VramSampler = NoVram
    return A.bake(a)
