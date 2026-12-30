"""Mends torn eye sockets of a freely moved control mesh. The solve holds visible skin well, but single vertices in the corners of the eyes can stay behind by many mm and fold the socket.
Inside the sockets, and where a vertex near an eye left its neighbours, the way from the clean start mesh is filled in smoothly from the skin around; every other vertex keeps its exact position.
python -I gnm_mend.py <work> <start gnm npz> <moved gnm npz> <out gnm npz> [options json]"""
import json, sys
import numpy as np
from scipy import sparse
from scipy.sparse.linalg import spsolve

W, A, B, OUT = sys.argv[1:5]; P = {"tear": 0.8, "near": 26.0, "grow": 1, "bend": 0.15}
if len(sys.argv) > 5: P.update(json.loads(sys.argv[5]))
a = np.load("%s/%s" % (W, A)); z = dict(np.load("%s/%s" % (W, B))); f = z["f"]; N = len(z["v"]); v0, v = a["v"].astype("f8") * 1e3, z["v"].astype("f8") * 1e3; q = f[f[:, 3] >= 0]
e = np.unique(np.sort(np.concatenate([f[:, [0, 1]], f[:, [1, 2]], q[:, [2, 3]], q[:, [3, 0]], f[f[:, 3] < 0][:, [2, 0]]]), 1), axis=0); M = sparse.csr_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), (N, N)); M = M + M.T; L = sparse.diags(np.asarray(M.sum(1)).ravel()) - M; deg = np.maximum(np.asarray(M.sum(1)).ravel(), 1)
D = v - v0; near = np.min([np.linalg.norm(v - k[:3] * 1e3, axis=1) for k in z["eye"]], 0) < P["near"]; sock = z["inner"] & near; free = sock.copy()
fill = lambda D, free: (lambda i, k: (lambda H, X: (X.__setitem__(i, spsolve(sparse.csc_matrix(H[i][:, i]), -H[i][:, k] @ D[k])), X)[1])(L / 1.0 + P["bend"] * (L.T @ sparse.diags(1 / deg) @ L), D.copy()))(np.where(free)[0], np.where(~free)[0])
for _ in range(30):  # add what is torn, then look again from the repaired state
    X = fill(D, free); off = np.linalg.norm(X - (M @ X) / deg[:, None], axis=1); new = near & ~free & (off > P["tear"])
    if not new.any(): break
    top = np.where(new)[0][np.argsort(-off[new])[:max(1, new.sum() // 3)]]; free[top] = True
for _ in range(P["grow"]): free |= near & (M @ (free & ~sock).astype(float) > 0)
X = fill(D, free); m = np.linalg.norm(X - D, axis=1); t = free & ~sock; print("socket", int(sock.sum()), "torn skin", int(t.sum()), "moved mm: socket max %.1f, skin median %.2f max %.1f" % (m[sock].max(), np.median(m[t]) if t.any() else 0, m[t].max() if t.any() else 0))
z["v"] = np.where(free[:, None], (v0 + X) * 1e-3, z["v"]).astype(z["v"].dtype); np.savez("%s/%s" % (W, OUT), **z)
