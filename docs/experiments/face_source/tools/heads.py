"""Loads every candidate head into one layout: metres, Y up, +Z front, eye midpoint at the origin.
python -I heads.py <face_source dir> <work dir>   (needs <work>/j4b.bin, see run.sh)
Writes <work>/<name>.npz: v, f (quads, -1 = triangle), eye (centre xyz + radius, left/right), parts for teeth/tongue."""
import gzip, os, struct, sys
from concurrent.futures import ThreadPoolExecutor
import numpy as np

SRC, WORK = sys.argv[1], sys.argv[2]


def tri_pad(f):
    f = np.asarray(f, "i4")
    return np.c_[f, np.full(len(f), -1)] if f.shape[1] == 3 else f


def sphere(p):
    a = np.c_[2 * p, np.ones(len(p))]
    x = np.linalg.lstsq(a, (p ** 2).sum(1), rcond=None)[0]
    return np.r_[x[:3], np.sqrt(x[3] + (x[:3] ** 2).sum())]


def compact(v, f):
    used = np.unique(f[f >= 0])
    m = np.full(len(v) + 1, -1); m[used] = np.arange(len(used))
    return v[used], m[f], used


def save(name, v, f, eyes, parts, scale_to=None, **extra):
    """eyes: 2x4 (left = +x first). parts: {name: (v, f)}."""
    eyes = np.array(sorted(eyes, key=lambda e: -e[0]), "f8")
    mid = eyes[:, :3].mean(0)
    s = 1.0 if scale_to is None else scale_to / np.linalg.norm(eyes[0, :3] - eyes[1, :3])
    eyes[:, :3] = (eyes[:, :3] - mid) * s; eyes[:, 3] *= s
    out = {"v": ((v - mid) * s).astype("f4"), "f": f.astype("i4"), "eye": eyes.astype("f4")}
    for k, (pv, pf) in parts.items():
        out["p_%s_v" % k] = ((pv - mid) * s).astype("f4"); out["p_%s_f" % k] = pf.astype("i4")
    np.savez(os.path.join(WORK, name + ".npz"), **out, **extra)
    print(name, len(v), "verts", len(f), "faces, ipd %.1f mm" % (1000 * np.linalg.norm(eyes[0, :3] - eyes[1, :3])),
          "ball", np.round(eyes[:, 3] * 1000, 1), "box", np.round(np.ptp(out["v"], 0) * 1000))


# ---------------------------------------------------------------- GNM Head v4 (Apache-2.0)
def gnm_sample(cls_gender, cls_eth, z):
    d = np.load(SRC + "/gnm/identity_decoder_model.npz")
    c = np.zeros((len(z), 6), "f4"); c[:, cls_gender] = 1; c[:, 2 + cls_eth] = 1
    x = np.concatenate([z, c], 1)
    for i, a in enumerate(d["activations"]):
        x = x @ d["kernel_%d" % i] + d["bias_%d" % i]
        if str(a) == "relu": x = np.maximum(x, 0)
    return x


def gnm(name, identity, vertices=None):
    z = np.load(SRC + "/gnm/gnm_head.npz")
    v = z["template_vertex_positions"] + np.tensordot(identity, z["vertex_identity_basis"], 1) if vertices is None else vertices
    g = {str(n): z["vertex_groups"][i] > 0.5 for i, n in enumerate(z["vertex_group_names"])}
    q, uv = z["quads"], z["quad_uvs"]
    on = lambda k: g[k][q].all(1)
    f = q[on("skin")]
    sv, sf, used = compact(v, f)
    parts = {"teeth": compact(v, q[on("teeth")])[:2], "gums": compact(v, q[on("gums") & ~on("teeth")])[:2], "tongue": compact(v, q[on("tongue")])[:2]}
    eyes = [sphere(v[g[s] & g["scleras"] & g["eye_exteriors"]] if (g[s] & g["scleras"] & g["eye_exteriors"]).sum() > 20 else v[g[s] & g["scleras"]]) for s in ("left_eye", "right_eye")]
    save(name, sv, sf, eyes, parts, uv=uv[on("skin")], lip=(g["upper_lip"] | g["lower_lip"])[used],
         inner=(g["mouth_sock"] | g["eye_sockets"])[used], ear=g["ears"][used], used=used)


# ---------------------------------------------------------------- ICT-FaceKit (MIT)
def ict_cache():
    if os.path.exists(WORK + "/ict.npz"): return
    d = SRC + "/ict/FaceXModel/"
    verts = lambda n: np.array([l.split()[1:4] for l in open(d + n + ".obj") if l[:2] == "v "], "f4")
    face = [[int(x.split("/")[0]) - 1 for x in l.split()[1:]] for l in open(d + "generic_neutral_mesh.obj") if l[:2] == "f "]
    names = sorted(n[:-4] for n in os.listdir(d) if n.startswith("identity") and n.endswith(".obj")); v = verts("generic_neutral_mesh")
    with ThreadPoolExecutor(8) as ex: delta = np.stack([x - v for x in ex.map(verts, names)])
    np.savez(WORK + "/ict.npz", v=v, f=np.array([a if len(a) == 4 else a + [-1] for a in face if len(a) < 5]), names=np.array(names), d=delta)


def ict(name, w, expr=None):
    z = np.load(WORK + "/ict.npz")
    names = [str(n) for n in z["names"]]
    v = z["v"].astype("f8")
    for i, x in enumerate(w): v += x * z["d"][names.index("identity%03d" % i)]
    for k, x in (expr or {}).items(): v += x * z["d"][names.index(k)]
    v *= 0.01
    f = z["f"]
    rng = lambda a, b: f[(f[:, :3] >= a).all(1) & (f.max(1) <= b)]
    sv, sf, used = compact(v, rng(0, 14061))
    parts = {"teeth": compact(v, rng(17039, 21450))[:2], "gums": compact(v, rng(14062, 17038))[:2],
             "lash": compact(v, rng(25351, 26718))[:2], "fluid": compact(v, rng(24591, 24998))[:2]}
    eyes = [sphere(v[21451:22221]), sphere(v[23021:23791])]
    inner = used > 11247
    save(name, sv, sf, eyes, parts, inner=inner, used=used)


def ict_fit(goal, reg=6.0):
    """Identity weights (inside the model's own shape space) that bring the ICT face closest to another head."""
    from scipy.spatial import cKDTree
    z = np.load(WORK + "/ict.npz"); g = np.load(WORK + "/" + goal + ".npz"); names = [str(n) for n in z["names"]]
    idx = np.arange(0, 9409); B = np.stack([z["d"][names.index("identity%03d" % i)][idx] for i in range(100)]) * 0.01
    v0 = z["v"][idx].astype("f8") * 0.01; tree = cKDTree(g["v"]); w = np.zeros(100); s, R, t = 1.0, np.eye(3), np.zeros(3)
    e = np.load(WORK + "/ict_mean.npz")["v"][:9409]; A = v0 - v0.mean(0); C = e - e.mean(0); s = np.sqrt((C ** 2).sum() / (A ** 2).sum()); t = e.mean(0) - s * v0.mean(0)
    for it in range(25):
        x = s * (v0 + np.tensordot(w, B, 1)) @ R.T + t; d, k = tree.query(x); m = d < np.quantile(d, 0.93); q = g["v"][k]
        a, b = (x[m] - x[m].mean(0)), (q[m] - q[m].mean(0)); U, S_, Vt = np.linalg.svd(b.T @ a); dR = U @ np.diag([1, 1, np.linalg.det(U @ Vt)]) @ Vt
        ds = S_.sum() / (a ** 2).sum(); R = dR @ R; s *= ds; t = ds * dR @ (t - x[m].mean(0)) + q[m].mean(0)
        goalp = ((q - t) @ R) / s; J = B[:, m].reshape(100, -1); y = (goalp[m] - v0[m]).ravel()
        w = np.linalg.solve(J @ J.T * 1e6 + reg * m.sum() * 0.02 * np.eye(100), J @ y * 1e6)
    print("ict fit: median distance %.2f mm, max |w| %.2f" % (np.median(d) * 1000, np.abs(w).max())); return w


# ---------------------------------------------------------------- MPFB hm08 (CC0)
def mpfb_base():
    p = WORK + "/hm08.npz"
    if not os.path.exists(p):
        v, vt, groups, gname = [], [], {}, ""
        for l in open(SRC + "/mpfb/repo/base.obj"):
            if l[:2] == "v ": v.append(l.split()[1:4])
            elif l[:3] == "vt ": vt.append(l.split()[1:3])
            elif l[:2] == "g ": gname = l.split()[1]
            elif l[:2] == "f ": groups.setdefault(gname, []).append([[int(a) for a in x.split("/")[:2]] for x in l.split()[1:]])
        b = np.array(groups["body"])
        pack = {"v": np.array(v, "f8"), "vt": np.array(vt, "f4"), "f": b[:, :, 0] - 1, "ft": b[:, :, 1] - 1}
        for k in ("helper-l-eye", "helper-r-eye", "helper-upper-teeth", "helper-lower-teeth", "helper-tongue"): pack[k] = np.array(groups[k])[:, :, 0] - 1
        for s in "lr":
            pack["lash_" + s] = np.unique(np.concatenate([np.array(groups[k])[:, :, 0].ravel() - 1 for k in groups if k.startswith("helper-%s-eyelashes" % s)]))
        np.savez(p, **pack)
    return np.load(p)


def target(v, path, w):
    for l in gzip.open(SRC + "/mpfb/repo/targets/" + path + ".target.gz", "rt"):
        a = l.split()
        if len(a) == 4 and a[0][0] != "#": v[int(a[0])] += w * np.array([float(x) for x in a[1:]])


def mpfb(name, targets):
    z = mpfb_base(); v = z["v"].copy()
    for k, w in targets.items():
        for side in (("l-", "r-") if "/*" in k else ("",)): target(v, k.replace("*", side), w)
    v *= 0.1
    f = z["f"]; top = v[z["helper-l-eye"].ravel(), 1].mean() - 0.27
    keep = (v[f][:, :, 1] > top).all(1) & (np.abs(v[f][:, :, 0]) < 0.16).all(1)
    sv, sf, used = compact(v, f[keep])
    eyes = [sphere(v[np.unique(z[k])]) for k in ("helper-l-eye", "helper-r-eye")]
    tf = np.concatenate([z["helper-upper-teeth"], z["helper-lower-teeth"]])
    save(name, sv, sf, eyes, {"teeth": compact(v, tf)[:2]}, uv=z["vt"][z["ft"][keep]], used=used)


# ---------------------------------------------------------------- J-4b head of the engine (MPFB topology, refined)
def j4b(name):
    b = open(WORK + "/j4b.bin", "rb").read(); nv, ni, na = struct.unpack("<III", b[:12])
    v = np.frombuffer(b, "<f4", nv * 3, 12).reshape(-1, 3).astype("f8")
    f = np.frombuffer(b, "<u4", ni, 12 + nv * 12).reshape(-1, 3).astype("i4")
    # Engine eyeballs (animation::fit_eye): centre 3, half width, upper 3, lower 3, ball 3, radius. The lash rows only place the layout origin.
    fit = np.frombuffer(b, "<f4", 28, 12 + nv * 12 + ni * 4 + na * 8).reshape(2, 14).astype("f8")
    z = mpfb_base(); eyes = []
    from scipy.spatial import cKDTree
    t = cKDTree(z["v"][:13380])
    for s, h in (("l", "helper-l-eye"), ("r", "helper-r-eye")):
        ids = np.unique(t.query(z["v"][z["lash_" + s]], k=1)[1])
        eyes.append(np.r_[v[ids].mean(0) - [0, 0, 0.0115], 0.0125])
    top = np.mean([e[1] for e in eyes]) - 0.27
    keep = (v[f][:, :, 1] > top).all(1) & (np.abs(v[f][:, :, 0]) < 0.16).all(1)
    sv, sf, used = compact(v, tri_pad(f[keep]))
    mid = np.mean([e[:3] for e in eyes], 0); fit[:, :3] -= mid; fit[:, 10:13] -= mid; fit[:, [4, 7]] -= mid[1]
    save(name, sv, sf, eyes, {}, used=used, fit=fit)


if __name__ == "__main__":
    rng = np.random.default_rng(7)
    j4b("j4b")
    gnm("gnm_mean", np.zeros(253, "f4"))
    smp = gnm_sample(0, 1, rng.standard_normal((400, 64)).astype("f4"))
    gnm("gnm_ea", smp.mean(0))
    ict_cache(); ict("ict_mean", [])
    ict("ict_ea", ict_fit("gnm_ea"))
    mpfb("mpfb_ea", {"macrodetails/asian-female-young": 1.0, "macrodetails/universal-female-young-averagemuscle-averageweight": 1.0})
    mpfb("mpfb_ea2", {"macrodetails/asian-female-young": 1.0, "macrodetails/universal-female-young-averagemuscle-averageweight": 1.0,
                      "nose/nose-width2-decr": 0.15, "nose/nose-width3-decr": 0.5, "nose/nose-point-width-decr": 0.25, "nose/nose-flaring-decr": 0.4, "nose/nose-point-up": 0.2,
                      "head/head-oval": 0.4, "cheek/*cheek-volume-decr": 0.4, "chin/chin-width-decr": 0.3, "mouth/mouth-cupidsbow-incr": 0.4, "ears/*ear-scale-incr": 0.3})
