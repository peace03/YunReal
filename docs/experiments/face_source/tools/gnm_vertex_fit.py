"""Leaves the shape space of the head model: moves every skin vertex freely so that outlines, surface normals and landmarks of three pictures agree.
Sparse Gauss-Newton with numpy and scipy, no differentiable renderer. Terms: occluding contour of the mesh to the marked outlines (point to line), normals as edge conditions
n*.(xj - xi) = 0, landmarks with the detector's own bias taken off, as-rigid-as-possible, bi-Laplacian and mirror symmetry of the displacement, anchors under the hair and on the neck.
python -I gnm_vertex_fit.py <face_source> <work> <start mesh .npz (first vertices = GNM skin)> <gnm npz> <head whose cam_/bias_ files are used> <views json> <mp_gnm.npz> <contours json> <out gnm npz> [options json]
Local data in, local data out."""
import json, os, sys
import numpy as np
from scipy import sparse
from scipy.ndimage import binary_dilation, gaussian_filter, map_coordinates
from scipy.optimize import least_squares
from scipy.sparse.linalg import splu
from scipy.spatial.transform import Rotation as Ro

HERE = os.path.dirname(os.path.abspath(__file__)); sm = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1)); unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-12)


def lib(name, *want):  # single functions out of the neighbour scripts, which run on import
    s = open(HERE + "/" + name, encoding="utf8").read(); g = {"np": np}
    for w in want: a = s.index("def " + w); b = s.find("\n\n\n", a); exec(s[a:b if b > 0 else None], g)
    return [g[w] for w in want]


subdivide, = lib("sculpt.py", "subdivide")
tri = lambda f: np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]])


def normals(v, t):
    fn = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); n = np.zeros_like(v)
    for k in range(3): np.add.at(n, t[:, k], fn)
    return unit(n)


def project(X, c):
    p = X @ c["R"].T + c["t"]; return p[:, :2] / p[:, 2:] * c["f"] + c["c"], p


def camera(path):
    c = json.load(open(path)); return dict(R=np.array(c["R"]), t=np.array(c["t"]), f=c["f"], c=np.array([c["cx"], c["cy"]]), w=c["w"], h=c["h"])


def depth(X, t, c):
    """1 / z on the pixel grid, triangles of similar size at once."""
    uv, p = project(X, c); a, b, d = uv[t].transpose(1, 0, 2); area = (b[:, 0] - a[:, 0]) * (d[:, 1] - a[:, 1]) - (b[:, 1] - a[:, 1]) * (d[:, 0] - a[:, 0]); t = t[area < -1e-9]; q = uv[t]; iz = 1 / p[t, 2]; lo = np.ceil(q.min(1)).astype(int); n = (np.floor(q.max(1)).astype(int) - lo + 1); buf = np.full(c["h"] * c["w"], -1.0); m = (n > 0).all(1); size = n.max(1)
    for k in (1, 2, 3, 4, 6, 8, 12, 16, 24, 40, 80):
        i = np.where(m & (size <= k))[0]; m = m & (size > k)
        for j in np.array_split(i, max(1, len(i) * k * k // 2000000)):
            if not len(j): continue
            x = lo[j, 0, None] + np.tile(np.arange(k), k); y = lo[j, 1, None] + np.repeat(np.arange(k), k); a, b, d = q[j].transpose(1, 0, 2); D = ((b[:, 1] - d[:, 1]) * (a[:, 0] - d[:, 0]) + (d[:, 0] - b[:, 0]) * (a[:, 1] - d[:, 1]))[:, None]
            u = ((b[:, 1] - d[:, 1])[:, None] * (x - d[:, :1]) + (d[:, 0] - b[:, 0])[:, None] * (y - d[:, 1:])) / D; w = ((d[:, 1] - a[:, 1])[:, None] * (x - d[:, :1]) + (a[:, 0] - d[:, 0])[:, None] * (y - d[:, 1:])) / D; ok = (u > -1e-6) & (w > -1e-6) & (1 - u - w > -1e-6) & (x >= 0) & (y >= 0) & (x < c["w"]) & (y < c["h"])
            zz = u * iz[j, :1] + w * iz[j, 1:2] + (1 - u - w) * iz[j, 2:]; np.maximum.at(buf, (y * c["w"] + x)[ok], zz[ok])
    return buf.reshape(c["h"], c["w"])


def contour(X, t, n, c, buf, tol=0.010):
    """Occluding contour as segments: ends (vertex a, vertex b, weight of b), picture position, picture normal, visible."""
    uv, p = project(X, c); eye = -c["R"].T @ c["t"]; s = (n * (eye - X)).sum(1); s = np.where(s == 0, 1e-12, s); q = s[t] > 0; m = q.any(1) & ~q.all(1); T = t[m]; S = s[T]; ends = []
    odd = np.where((S > 0).sum(1) == 1, (S > 0).argmax(1), (S < 0).argmax(1)); r = np.arange(len(T))
    for k in (1, 2): a, b = T[r, odd], T[r, (odd + k) % 3]; ends.append((a, b, s[a] / (s[a] - s[b])))
    pos = np.stack([uv[a] * (1 - w)[:, None] + uv[b] * w[:, None] for a, b, w in ends], 1); nn = unit(sum(n[a] * (1 - w)[:, None] + n[b] * w[:, None] for a, b, w in ends)) @ c["R"].T; z = sum(p[a, 2] * (1 - w) + p[b, 2] * w for a, b, w in ends) / 2
    mid = pos.mean(1); i = np.round(mid).astype(int); ok = (i > 1).all(1) & (i[:, 0] < c["w"] - 2) & (i[:, 1] < c["h"] - 2); near = np.full(len(T), 9.0)
    near[ok] = np.min([1 / np.maximum(buf[i[ok, 1] + dy, i[ok, 0] + dx], 1e-3) for dy in (-1, 0, 1) for dx in (-1, 0, 1)], 0); return ends, pos, unit(nn[:, :2]), ok & (near > z - tol)


def match(tp, tn, ends, pos, nn, good, reach):
    """For every marked point the crossing of its normal with the nearest fitting contour segment -> index of the segment (-1 none), position along it, signed distance (model - mark, outwards positive)."""
    d = pos[None] - tp[:, None, None]; tg = np.stack([-tn[:, 1], tn[:, 0]], 1); a = (d * tg[:, None, None]).sum(-1); o = (d * tn[:, None, None]).sum(-1); w = a[..., 0] / np.where(np.abs(a[..., 0] - a[..., 1]) < 1e-9, 1e-9, a[..., 0] - a[..., 1]); hit = (a[..., 0] * a[..., 1] <= 0) & (nn @ tn.T > 0.5).T & good[None]
    o = o[..., 0] * (1 - w) + o[..., 1] * w; c = np.where(hit & (np.abs(o) < reach), np.abs(o), 1e9); j = c.argmin(1); r = np.arange(len(tp)); ok = c[r, j] < 1e8; return np.where(ok, j, -1), np.clip(w[r, j], 0, 1), np.where(ok, o[r, j], np.nan)


def corner(tp, tn, ends, pos, good, j, u, o, reach=14.0):
    """Marked points no contour crosses (ear lobe rounder than the mesh) pull the nearest end of the outline."""
    k = np.where(good)[0]; m = np.where(j < 0)[0]
    if not len(k) or not len(m): return j, u, o
    q = pos[k].reshape(-1, 2); d = np.linalg.norm(tp[m][:, None] - q[None], axis=2); i = d.argmin(1); ok = d[np.arange(len(m)), i] < reach; j, u, o = j.copy(), u.copy(), o.copy(); j[m[ok]] = k[i[ok] // 2]; u[m[ok]] = i[ok] % 2; o[m[ok]] = ((q[i[ok]] - tp[m[ok]]) * tn[m[ok]]).sum(1); return j, u, o


def groups(g, gn):
    """Vertex sets the marked lines may touch."""
    name = [str(x) for x in gn["vertex_group_names"]]; G = {k: gn["vertex_groups"][i][g["used"]] > 0.5 for i, k in enumerate(name)}; v = g["v"]; ear = G["ears"]; face = ~ear & ~G["mouth_sock"] & (v[:, 1] > -0.128) & (v[:, 2] > -0.085); return G, dict(jaw=face, brow=face, profile=face, ear=ear, nostril=G["nose_region"], nostril2=G["nose_region"])


def main():
    SRC, W, START, GNM, CAM, VJ, MAP, CJ, OUT = sys.argv[1:10]
    P = {"its": 24, "views": ["left", "front", "right"], "contour": 1.6, "normal": 0.55, "arap": 0.10, "bend": 1.2, "sym": 0.05, "lm": 0.35, "side_lm": 0.35, "anchor": 0.02, "pose": 1, "stiff0": 12.0, "ear_bend": 1.0, "ear_front": 0.4, "chin_side": 0.12, "ear_detail": 0.0, "lid_detail": 1.0, "ear_normal": 0.3, "detail": 2.0, "detail_bend": 0.35, "comp": 6, "reach": 30, "face_only": [], "unbias": 0.0, "out_v": ""}
    if len(sys.argv) > 10: P.update(json.loads(sys.argv[10]) if sys.argv[10].startswith("{") else json.load(open(sys.argv[10])))
    gn = np.load(SRC + "/gnm/gnm_head.npz", allow_pickle=True); g = dict(np.load(W + "/" + GNM)); f = g["f"]; t = tri(f); N = len(g["v"]); G, allow = groups(g, gn); C = json.load(open(CJ)); inv = np.full(20000, -1); inv[g["used"]] = np.arange(N); mirror = inv[gn["mirror_indices"][g["used"]]]
    X0 = np.load(W + "/" + START)["v"][:N].astype("f8"); quad = f[f[:, 3] >= 0]; E = np.concatenate([f[:, [0, 1]], f[:, [1, 2]], quad[:, [2, 3]], quad[:, [3, 0]], f[f[:, 3] < 0][:, [2, 0]]]); E = np.unique(np.sort(E, 1), axis=0); ne = len(E); r = np.arange(ne)
    D = sparse.csr_matrix((np.r_[-np.ones(ne), np.ones(ne)], (np.r_[r, r], np.r_[E[:, 0], E[:, 1]])), (ne, N)); deg = np.bincount(E.ravel(), minlength=N); Lap = sparse.diags(1 / np.maximum(deg, 1)) @ (D.T @ D)
    # linings of mouth and sockets were pushed about by the last sculpt: take them from the model and let them follow the rim
    inner = G["mouth_sock"] | (G["eye_sockets"] & ~G["skin_exterior"]) | ~G["skin_exterior"] & (G["eye_sockets"] | G["mouth_sock"]); d = X0 - g["v"]; ii, oo = np.where(inner)[0], np.where(~inner)[0]; LL = Lap.tocsr(); fill = lambda q: splu(sparse.csc_matrix(LL[ii][:, ii] + 1e-9 * sparse.eye(len(ii)))).solve(-(LL[ii][:, oo] @ q[oo])); d[ii] = fill(d); X0 = g["v"] + d; print("inner", len(ii), "of", N)
    el = np.linalg.norm(X0[E[:, 1]] - X0[E[:, 0]], axis=1); e0 = X0[E[:, 1]] - X0[E[:, 0]]; m = np.load(MAP); ids = inv[m["ids"][:468]]; bc = m["bc"][:468]; sd = m["sd"][:468]
    use_lm = np.zeros(468, bool); skin = open(HERE + "/gnm_mv_eval.py", encoding="utf8").read(); GR = eval(skin[skin.index("GROUPS = ") + 9:skin.index("\n", skin.index("GROUPS = "))]); LMV = (X0[ids] * bc[:, :, None]).sum(1); use_lm[:] = (sd < 0.004) & (np.abs(LMV[:, 0]) < 0.055) & (LMV[:, 1] < 0.012) & (LMV[:, 1] > -0.092)
    V = []
    for w in json.load(open(VJ)):
        if w["name"] not in P["views"]: continue
        c = camera("%s/cam_%s_%s.json" % (W, CAM, w["name"])); L = np.load(w["landmarks"])[:468, :2] + np.load("%s/bias_%s_%s.npy" % (W, CAM, w["name"])); nr = np.load("%s/nr_%s.npy" % (W, w["name"])); from PIL import Image
        a = np.asarray(Image.open(w["image"]).convert("RGB")).astype("f8"); lum = gaussian_filter(a.mean(2), 0.7); hair = binary_dilation(lum < 88, iterations=2); bg = binary_dilation((a.max(2) - a.min(2) < 16) & (lum > 170), iterations=1); V.append(dict(name=w["name"], side=w["side"], cam=c, L=L, nr=nr, ok=(~hair & ~bg & (nr[..., 3] > 0.5)).astype("f8"), lines=C[w["name"]], low=max(q[1] for l in C[w["name"]].values() for q in l["p"]) - 28))
    eyes = np.load(W + "/" + START)["eye"]; ed = np.min([np.linalg.norm(X0 - q[:3], axis=1) - q[3] for q in eyes], 0)
    soft_ = np.maximum.reduce([(G["upper_lip"] | G["lower_lip"]) * 1.0, G["nose_region"] * sm(-0.026, -0.032, X0[:, 1]), P["lid_detail"] * sm(0.007, 0.003, ed) * G["hockey_mask"], 0.8 * G["upper_lip_region"] * sm(0.016, 0.009, np.abs(X0[:, 0])), P["ear_detail"] * G["ears"]])
    for _ in range(3): soft_ = 0.5 * soft_ + 0.5 * (abs(D).T @ (abs(D) @ soft_) - deg * soft_) / np.maximum(deg, 1)
    gain = (1 + (P["detail"] - 1) * soft_) * np.where(G["ears"], P["ear_normal"], 1.0); ease = 1 + (P["detail_bend"] - 1) * soft_
    anchor = np.maximum.reduce([sm(-0.060, -0.095, X0[:, 2]) * (~G["ears"]), sm(-0.125, -0.165, X0[:, 1]), sm(0.060, 0.085, X0[:, 1])]); X = X0.copy(); I3 = sparse.eye(3); rep = {}
    k3 = lambda A: sparse.kron(A, I3, format="csr"); Bi = k3(Lap); Dx = k3(sparse.diags(1 / el) @ D); keep = mirror >= 0; s = np.where(keep)[0]; mi = sparse.diags([-1.0, 1.0, 1.0]); Sy = sparse.kron(sparse.csr_matrix((np.ones(len(s)), (s, s)), (N, N)), I3) - sparse.kron(sparse.csr_matrix((np.ones(len(s)), (s, mirror[s])), (N, N)), mi)
    A0 = []
    for it in range(P["its"]):
        n = normals(X, t); rows, rhs = [], []; soft = 0.35 + 0.65 * min(1, it / (0.6 * P["its"])); info = []
        for w in V:
            c = w["cam"]
            if P["pose"] and it: refine_pose(w, X, ids, bc, use_lm, t, n, allow, P)
            uv, p = project(X, c); buf = w["buf"] = depth(X, t, c); eye = -c["R"].T @ c["t"]; vd = unit(eye - X); fac = (n * vd).sum(1); samp = lambda a: map_coordinates(a, [uv[:, 1], uv[:, 0]], order=1, mode="nearest"); zb = 1 / np.maximum(samp(buf), 1e-3); vis = (p[:, 2] < zb + 0.004) & (fac > 0.05) & ~inner
            J = c["f"] / p[:, 2][:, None, None] * (c["R"][None, :2] - (p[:, :2] / p[:, 2:])[:, :, None] * c["R"][None, 2:])  # d uv / d x
            # outlines
            ends, pos, nn, seen = contour(X, t, n, c, buf); tt = ends[0][0]
            for name, l in w["lines"].items():
                tp, tn = np.array(l["p"])[::2], np.array(l["n"])[::2]; good = seen & allow[name][ends[0][0]] & allow[name][ends[1][0]]; j, u, o = match(tp, tn, ends, pos, nn, good, P["reach"] if "nostril" not in name else 9); j, u, o = corner(tp, tn, ends, pos, good, j, u, o) if name == "ear" and w["side"] else (j, u, o); h = np.where(j >= 0)[0]; info.append("%s %.2f/%d" % (name, np.nanmean(np.abs(o)), len(tp) - len(h))); rep.setdefault(w["name"], {})[name] = o
                if not len(h): continue
                k = 1.0 / np.maximum(1.0, np.abs(o[h]) / 12); W1 = P["contour"] * np.sqrt(k) * (1 - (1 - P["chin_side"]) * sm(0.45, 0.85, tn[h, 1]) * (tp[h, 1] > w["low"]) if name == "profile" else 1.0) * (P["ear_front"] if name == "ear" and not w["side"] else 1.0); A = sparse.csr_matrix((len(h), 3 * N))
                for (a, b, s_), q in zip(ends, (1 - u[h], u[h])):
                    for vi, wt in ((a[j[h]], (1 - s_[j[h]]) * q), (b[j[h]], s_[j[h]] * q)): jn = (J[vi] * tn[h][:, :, None]).sum(1) * wt[:, None]; A = A + sparse.csr_matrix((jn.ravel(), (np.repeat(np.arange(len(h)), 3), (vi[:, None] * 3 + np.arange(3)).ravel())), A.shape)
                x = X.ravel(); rows.append(sparse.diags(W1) @ A); rhs.append(W1 * (A @ x - o[h]))
            # normals
            q = np.stack([samp(w["nr"][..., k]) for k in range(3)], 1); q = unit(q) * [1, -1, -1]; nt = q @ c["R"]; ok = samp(w["ok"]); wn = vis * ok * sm(0.10, 0.45, fac) * (ed > 0.0012); w.update(vis=vis, nt=nt, wn=wn, fac=fac); a, b = E.T; we = np.minimum(wn[a], wn[b]); h = np.where(we > 0.02)[0]; tgt = unit(nt[a[h]] + nt[b[h]]); W2 = P["normal"] * soft * np.sqrt(we[h]) * np.minimum(gain[a[h]], gain[b[h]]) / el[h] * (0.8 if w["side"] else 1.0) * 1.0
            A = sparse.csr_matrix((np.c_[-tgt, tgt].ravel(), (np.repeat(np.arange(len(h)), 6), np.c_[a[h][:, None] * 3 + np.arange(3), b[h][:, None] * 3 + np.arange(3)].ravel())), (len(h), 3 * N)); rows.append(sparse.diags(W2) @ A); rhs.append(np.zeros(len(h))); info.append("n %.1f" % np.degrees(np.arccos(np.clip((n * nt).sum(1), -1, 1)))[wn > 0.3].mean())
            # landmarks
            pl = (X[ids] * bc[:, :, None]).sum(1); fl = (n[ids].mean(1) * unit(eye - pl)).sum(1); h = np.where(use_lm & (fl > (0.25 if w["side"] else 0.1)))[0]; ul, pp = project(pl, c); e = ul[h] - w["L"][h]; ee = np.linalg.norm(e, axis=1); W3 = (P["side_lm"] if w["side"] else P["lm"]) / np.sqrt(1 + (ee / 3) ** 2); Jl = c["f"] / pp[h, 2][:, None, None] * (c["R"][None, :2] - (pp[h, :2] / pp[h, 2:])[:, :, None] * c["R"][None, 2:]); info.append("lm %.2f" % ee.mean())
            A = sparse.csr_matrix(((Jl[:, :, None] * bc[h][:, None, :, None]).ravel(), (np.repeat(np.arange(2 * len(h)), 9), np.repeat((ids[h][:, :, None] * 3 + np.arange(3)).reshape(len(h), 1, 9), 2, 1).ravel())), (2 * len(h), 3 * N)); W3 = np.repeat(W3, 2); rows.append(sparse.diags(W3) @ A); rhs.append(W3 * (A @ X.ravel() - e.ravel()))
        # rigidity: rotation per vertex from its edges
        e1 = X[E[:, 1]] - X[E[:, 0]]; H = np.zeros((N, 3, 3)); o = np.einsum("ij,ik->ijk", e0, e1) / el[:, None, None] ** 2; np.add.at(H, E[:, 0], o); np.add.at(H, E[:, 1], o); U, _, Vt = np.linalg.svd(H); R = np.einsum("nji,nkj->nik", Vt, U); bad = np.linalg.det(R) < 0; Vt[bad, 2] *= -1; R = np.einsum("nji,nkj->nik", Vt, U)
        want = 0.5 * (np.einsum("nij,nj->ni", R[E[:, 0]], e0) + np.einsum("nij,nj->ni", R[E[:, 1]], e0)); ar = P["arap"] * np.where(inner[E].any(1), 6.0, 1.0) * 30; rows.append(sparse.diags(np.repeat(ar, 3)) @ Dx); rhs.append((ar[:, None] * want / el[:, None]).ravel())
        bw = np.repeat(P["bend"] * 1000 / 3 * ease * np.where(G["ears"], P["ear_bend"], 1.0) * P["stiff0"] ** max(0.0, 1 - it / (0.65 * P["its"])), 3); rows.append(sparse.diags(bw) @ Bi); rhs.append(bw * (Bi @ X0.ravel())); rows.append(P["sym"] * 1000 * Sy); rhs.append(P["sym"] * 1000 * (Sy @ X0.ravel())); aw = np.repeat(P["anchor"] * 1000 * (0.02 + 30 * anchor), 3); rows.append(sparse.diags(aw)); rhs.append(aw * X0.ravel())
        A = sparse.vstack(rows, format="csr"); b = np.concatenate(rhs); X = splu((A.T @ A).tocsc(), permc_spec="MMD_AT_PLUS_A", options=dict(SymmetricMode=True), diag_pivot_thresh=0.0).solve(A.T @ b).reshape(-1, 3); print(it, " | ".join(info), "move mm %.2f" % (1000 * np.linalg.norm(X - X0, axis=1).mean()), flush=True)
    # the later subdivision pulls the surface inside the control mesh: push the control mesh out until its smooth surface passes through the solved points
    c = X.copy(); rim = inner.astype(float)  # not at the lid and lip rims, there it only folds them
    for _ in range(3): rim = np.maximum(rim, (abs(D).T @ (abs(D) @ rim) - deg * rim > 0) * 1.0)
    for _ in range(P["comp"]): s1, f1, _a = subdivide(c, f, {}); s2 = subdivide(s1, f1, {})[0][:N]; c += np.where(rim[:, None] > 0, 0, 0.8 * (X - s2))
    if P["comp"]: print("control mesh: surface error mm %.3f" % (1000 * np.linalg.norm(X - s2, axis=1)[rim == 0].mean()))
    dl = c - g["v"]; d = c - X0; lipv = (G["upper_lip"] | G["lower_lip"]); up, lo = (X - g["v"])[G["upper_lip"]].mean(0), (X - g["v"])[G["lower_lip"]].mean(0)
    for k in [k for k in g if k.startswith("p_") and k.endswith("_v")]: q = g[k]; mid = np.median(q[:, 1]) if "tongue" in k else -0.066; s = sm(mid - 0.004, mid + 0.004, q[:, 1])[:, None] if "tongue" not in k else 0.0; g[k] = (q + s * up + (1 - s) * lo).astype("f4")
    g["v"] = c.astype("f4"); g["delta"] = dl.astype("f4"); np.savez(W + "/" + OUT, **g); np.savez(W + "/" + OUT.replace(".npz", "_dbg.npz"), X=X, X0=X0, **{"cam_" + w["name"]: np.c_[w["cam"]["R"], w["cam"]["t"]] for w in V})
    for w in V: c = w["cam"]; json.dump(dict(R=c["R"].tolist(), t=c["t"].tolist(), f=c["f"], cx=c["c"][0], cy=c["c"][1], w=c["w"], h=c["h"], scale=2), open("%s/cam_%s_s_%s.json" % (W, OUT[4:-4], w["name"]), "w"))
    print("saved", OUT, "teeth moved mm", np.round(up * 1000, 2), np.round(lo * 1000, 2))


def refine_pose(w, X, ids, bc, use, t, n, allow, P):
    """Small rigid correction of one view from outlines and landmarks."""
    c = w["cam"]; ends, pos, nn, seen = contour(X, t, n, c, w["buf"], 0.015); Q, O, T_ = [], [], []
    for name, l in w["lines"].items():
        tp, tn = np.array(l["p"])[::3], np.array(l["n"])[::3]; j, u, o = match(tp, tn, ends, pos, nn, seen & allow[name][ends[0][0]] & allow[name][ends[1][0]], P["reach"]); h = j >= 0; P3 = [X[a[j[h]]] * (1 - s[j[h]])[:, None] + X[b[j[h]]] * s[j[h]][:, None] for a, b, s in ends]; Q.append(P3[0] * (1 - u[h])[:, None] + P3[1] * u[h][:, None]); O.append(tn[h]); T_.append(tp[h])
    Q, O, T_ = map(np.concatenate, (Q, O, T_)); pl = (X[ids] * bc[:, :, None]).sum(1); eye = -c["R"].T @ c["t"]; h = use & ((n[ids].mean(1) * unit(eye - pl)).sum(1) > 0.15)

    def res(q):
        d = dict(c, R=Ro.from_rotvec(q[:3]).as_matrix() @ c["R"], t=c["t"] + q[3:] * [0.1, 0.1, 1]); return np.r_[((project(Q, d)[0] - T_) * O).sum(1) * 0.5, (project(pl[h], d)[0] - w["L"][h]).ravel() * 0.4]

    q = least_squares(res, np.zeros(6), loss="soft_l1", x_scale=[0.02, 0.02, 0.02, 0.01, 0.01, 0.02]).x; c["t"] = c["t"] + q[3:] * [0.1, 0.1, 1]; c["R"] = Ro.from_rotvec(q[:3]).as_matrix() @ c["R"]


if __name__ == "__main__": main()
