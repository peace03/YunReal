"""Finds the 253 GNM identity numbers whose face has written-down proportions (short jaw line, large almond eyes, short raised
nose, soft volume; nobody's photo is read), one set per candidate, and writes the rest of the target for sculpt.py.
python -I identity.py <face_source> <work> <candidates.json>   -> <work>/gnm_v3x.npz and <work>/v3x_params.json"""
import importlib.util, json, os, sys
import numpy as np

SRC, WORK, CAND = sys.argv[1:4]
sp = importlib.util.spec_from_file_location("heads", os.path.join(os.path.dirname(os.path.abspath(__file__)), "heads.py")); sys.argv = ["heads.py", SRC, WORK]
heads = importlib.util.module_from_spec(sp); sp.loader.exec_module(heads)
C = json.load(open(CAND)); base = C["base"]
g = np.load(SRC + "/gnm/gnm_head.npz"); T0, B = g["template_vertex_positions"].astype("f8"), g["vertex_identity_basis"].astype("f8")
grp = {str(n): g["vertex_groups"][i] > 0.5 for i, n in enumerate(g["vertex_group_names"])}
rows = [np.array(l.split(), float) for l in open(SRC + "/gnm/head_sparse_68.txt")]; rows = [(a[0::2].astype(int), a[1::2] / a[1::2].sum()) for a in rows if len(a) == 6]
ball = [np.where(grp[s] & grp["scleras"])[0] for s in ("left_eye", "right_eye")]
MIR = dict(zip(range(9, 17), range(7, -1, -1))) | dict(zip(range(22, 27), range(21, 16, -1))) | {35: 31, 34: 32, 45: 36, 44: 37, 43: 38, 42: 39, 47: 40, 46: 41, 54: 48, 53: 49, 52: 50, 55: 59, 56: 58, 64: 60, 63: 61, 65: 67}
mid0 = np.mean([T0[b].mean(0) for b in ball], 0); midB = np.mean([B[:, b].mean(1) for b in ball], 0)  # the origin sculpt.py uses
L0 = np.array([(T0[i] * w[:, None]).sum(0) for i, w in rows]) - mid0; LB = np.stack([(B[:, i] * w[None, :, None]).sum(1) for i, w in rows], 1) - midB[:, None]
front = np.where(grp["hockey_mask"] & grp["skin_exterior"] & ~grp["nose_region"])[0]; front = front[::max(1, len(front) // 600)]
pool = heads.gnm_sample(0, 1, np.random.default_rng(7).standard_normal((400, 64)).astype("f4")).astype("f8"); mean = pool.mean(0)
for name, c in C["faces"].items():
    if "identity" in c:  # numbers from gnm_fit_photo.py, local file; the fitted shape stays as it is
        if not os.path.exists(WORK + "/" + c["identity"]): continue
        heads.gnm("gnm_" + name, np.load(WORK + "/" + c["identity"])["identity"]); json.dump({**C["sculpt"], "warp": 0.0, **c.get("sculpt", {})}, open(WORK + "/" + name + "_params.json", "w"))
        json.dump({"lash": 1.3, **c.get("look2", {}), "look": {**C["look"], **c.get("look", {})}}, open(WORK + "/" + name + "_look.json", "w")); print(name, "fitted identity"); continue
    t = {**base, **c.get("T", {})}; t = {int(k): v for k, v in t.items()}
    pts = [(k, v) for k, v in t.items()] + [(MIR[k], [None if v[0] is None else -v[0], v[1], v[2]]) for k, v in t.items() if k in MIR]
    J, r = [], []
    for k, p in pts:
        s = 1.6e-3 if 17 <= k < 27 else 0.7e-3
        for a in range(3):
            if p[a] is not None: J.append(LB[:, k, a] / s); r.append((p[a] * 1e-3 - L0[k, a]) / s)
    w0 = mean + C.get("own", 0.55) * (pool[c["seed"]] - mean)  # a different starting person each time, synthetic too
    J, r = np.array(J), np.array(r); n = len(r); Z = B[:, front, 2] - midB[None, :, 2].T; s = C.get("depth_mm", 2.0) * 1e-3 * np.sqrt(len(front) / 60)  # the depth of the face stays that of the starting person
    J, r = np.r_[J, Z.T / s], np.r_[r, Z.T @ w0 / s]
    lam = C.get("prior", 3.0); w = w0 + np.linalg.solve(J.T @ J + lam * np.eye(253), J.T @ (r - J @ w0))
    e = np.abs(J @ w - r)[:n] * 0.7
    heads.gnm("gnm_" + name, w.astype("f4")); np.save(WORK + "/" + name + "_identity.npy", w.astype("f4"))
    json.dump({**C["sculpt"], **c.get("sculpt", {}), "T": {str(k): v for k, v in t.items()}}, open(WORK + "/" + name + "_params.json", "w"))
    if "look" in C: json.dump({"lash": 1.3, **c.get("look2", {}), "look": {**C["look"], **c.get("look", {})}}, open(WORK + "/" + name + "_look.json", "w"))
    print(name, "identity |w| rms %.2f max %.2f; distance to target mm: median %.2f, 90%% %.2f" % (np.sqrt((w ** 2).mean()), np.abs(w).max(), np.median(e), np.quantile(e, 0.9)))
