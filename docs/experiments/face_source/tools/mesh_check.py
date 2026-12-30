"""Self-intersections and flipped faces of finished heads. blender -b --factory-startup --disable-autoexec -P mesh_check.py -- <work> <out json> [mark] <head> ..   ("mark" also writes <head>_bad.npz with a_bad for render.py option "wire")
"lining" = the inside of sockets and mouth, hidden behind the eyeballs and lips (mask from the sculpt file given as head:sculpt).
A pair counts when two triangles cross that share no corner and are no direct neighbours. Eyeballs and teeth are not part of the skin."""
import json, os, sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from corner import corner_sheet  # noqa: E402
from mathutils.bvhtree import BVHTree

W, OUT, *H = sys.argv[sys.argv.index("--") + 1:]; rep = {}; MARK = "mark" in H; H = [h for h in H if h != "mark"]
for h in H:
    h, _, sc = h.partition(":"); z = np.load("%s/%s.npz" % (W, h)); v = z["v"].astype("f8") * 1000; f = z["f"]; t = np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]]); q = BVHTree.FromPolygons(v.tolist(), t.tolist(), epsilon=0.0).overlap(BVHTree.FromPolygons(v.tolist(), t.tolist(), epsilon=0.0)); p = np.array(q, int).reshape(-1, 2); p = p[p[:, 0] < p[:, 1]]; ok = np.array([not (set(a) & set(b)) for a, b in zip(t[p[:, 0]].tolist(), t[p[:, 1]].tolist())], bool) if len(p) else np.zeros(0, bool); p = p[ok]
    fn = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); n = np.zeros_like(v)
    for k in range(3): np.add.at(n, t[:, k], fn)
    n /= np.maximum(np.linalg.norm(n, axis=1), 1e-12)[:, None]; flip = (fn * n[t].sum(1)).sum(1) < 0; c = v[t].mean(1); e = z["eye"][:, :3] * 1000; L = z["lm"] * 1000; inn = np.load("%s/%s.npz" % (W, sc or h))["a_inner"][t].max(1) > 0.02; near = lambda x: np.select([np.min([np.linalg.norm(x - k, axis=1) for k in e], 0) < 24, (np.abs(x[:, 0]) > 62), (np.abs(x[:, 0]) < 32) & (x[:, 1] < L[33, 1] - 3) & (x[:, 1] > L[57, 1] - 8), (np.abs(x[:, 0]) < 22) & (x[:, 1] >= L[33, 1] - 3) & (x[:, 1] < L[29, 1])], ["eyes", "ears", "mouth", "nose"], "rest"); cnt = lambda i: dict({k: int(((near(c[i]) == k) & ~inn[i]).sum()) for k in ("eyes", "ears", "mouth", "nose", "rest")}, lining=int(inn[i].sum()))
    rep[h] = {"faces": len(t), "crossing_pairs": int(len(p)), "crossing_faces": int(len(np.unique(p))), "where": cnt(np.unique(p)) if len(p) else {}, "flipped": int(flip.sum()), "flipped_where": cnt(np.where(flip)[0])}; print(h, json.dumps(rep[h]))
    q = json.loads(str(z["look"])).get("conj") if "look" in z.files else None
    if q:  # sheet over the inner corner: its own crossings and flips, how far it is open, how far it stands in front of the skin next to it
        rep[h]["corner"] = []
        for i in range(2):
            sv, sf = corner_sheet(z, i, q)[:2]; sv = sv * 1000; st = np.concatenate([sf[:, :3], sf[:, [0, 2, 3]]]); tr = BVHTree.FromPolygons(sv.tolist(), st.tolist(), epsilon=0.0); pr = [(a, b) for a, b in tr.overlap(BVHTree.FromPolygons(sv.tolist(), st.tolist(), epsilon=0.0)) if a < b and not set(st[a]) & set(st[b])]
            nz = np.cross(sv[st[:, 1]] - sv[st[:, 0]], sv[st[:, 2]] - sv[st[:, 0]])[:, 2]; g = sv.reshape(60, 28, 3); near = v[np.min([np.linalg.norm(v - x, axis=1) for x in g[::12, ::9].reshape(-1, 3)], 0) < 2.0]; j = np.argmin(np.linalg.norm(near[:, None, :2] - sv[None, ::7, :2], axis=2), 0)
            rep[h]["corner"].append({"crossing_pairs": len(pr), "flipped": int((nz < 0).sum()), "opening_mm": round(float((g[:, -1, 1] - g[:, 0, 1]).max()), 2), "in_front_of_skin_mm": round(float(np.percentile(sv[::7, 2] - near[j, 2], 95)), 2)})
        print("   inner corner", json.dumps(rep[h]["corner"]))
    if MARK: a = np.zeros(len(v), "f4"); a[t[np.unique(np.r_[p.ravel(), np.where(flip)[0]]).astype(int)]] = 1; np.savez("%s/%s_bad.npz" % (W, h), **{k: z[k] for k in z.files if k not in ("look", "fuzz", "fuzz_r", "groom", "groom_r", "groom_dull")}, a_bad=a)
json.dump(rep, open(OUT, "w"))
