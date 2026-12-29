"""Neutral head from gnm_match.py, then a smooth warp of its surface onto what the 253 numbers cannot reach (lid line, nose tip, jaw line).
Local only. python -I gnm_refine.py <face_source> <work> <match .npz> <mp_gnm.npz> <out name> [shift .npz: camera-plane mm per landmark, from the last render] [params json]"""
import importlib.util, json, os, sys
import numpy as np
from scipy.spatial.distance import cdist

SRC, WORK, MATCH, MAP, OUT = sys.argv[1:6]; SHIFT = sys.argv[6] if len(sys.argv) > 6 and sys.argv[6] != "-" else None; P = {"eye": 0.6, "low": 0.0, "sym": 0.6, "sigma_mm": 6.0, "cap_mm": 3.0}
if len(sys.argv) > 7: P.update(json.loads(sys.argv[7]))
sp = importlib.util.spec_from_file_location("heads", os.path.join(os.path.dirname(os.path.abspath(__file__)), "heads.py")); sys.argv = ["heads.py", SRC, WORK]
heads = importlib.util.module_from_spec(sp); sp.loader.exec_module(heads)
g = np.load(SRC + "/gnm/gnm_head.npz"); a = np.load(MATCH); m = np.load(MAP); en = [str(n) for n in g["expression_names"]]; mir = g["mirror_indices"]; V0 = g["template_vertex_positions"].astype("f8")
eye = np.array([("eye" in n) for n in en]); low = np.array([n.startswith("lower") for n in en]); e = a["expression"].astype("f8")
d = np.tensordot(a["identity"].astype("f8"), g["vertex_identity_basis"], 1); x = np.tensordot(e * eye, g["expression_basis"], 1) * P["eye"] + np.tensordot(e * low, g["expression_basis"], 1) * P["low"]
fl = np.array([-1.0, 1, 1]); x = 0.5 * (x + x[mir] * fl); d = d + P["sym"] * 0.5 * (d[mir] * fl - d) * 1.0
if SHIFT:
    s = np.load(SHIFT); ids, bc = m["ids"][:468], m["bc"][:468]; use = s["use"]; D = s["d"] * 1e-3; p = ((V0 + d + x)[ids] * bc[:, :, None]).sum(1)
    q = p * fl; j = cdist(q, p).argmin(1); D = np.where((cdist(q, p).min(1) < 0.006)[:, None], (1 - P["sym"] * 0.5) * D + P["sym"] * 0.5 * D[j] * fl, D)
    p, D = p[use], D[use]; V = V0 + d + x; D *= np.minimum(1, P["cap_mm"] * 1e-3 / np.maximum(np.linalg.norm(D, axis=1), 1e-9))[:, None]
    # local averages, wide enough not to fold the surface; fades out away from the landmarks
    S = P["sigma_mm"] * 1e-3; dn = np.exp(-0.5 * cdist(p, p) ** 2 / S ** 2).sum(1); K = np.exp(-0.5 * cdist(V, p) ** 2 / S ** 2) / dn; w = K.sum(1); x = x + K @ D / (w + 0.08)[:, None]
heads.gnm(OUT, a["identity"].astype("f4"), vertices=(V0 + d + x).astype("f4"))
