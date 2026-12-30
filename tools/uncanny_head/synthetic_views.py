"""Three pictures of an invented head, rendered by this pipeline itself, with the marks that a person would otherwise draw by hand: a self test of "run.py fit" without any outside picture.
python synthetic_views.py <face_source> <out dir> [seed]   -> <out dir>/{left,front,right}.png and config.json for run.py"""
import json, os, subprocess, sys
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import gnm_vertex_fit as K  # noqa: E402

SRC, OUT = (os.path.abspath(p).replace("\\", "/") for p in sys.argv[1:3]); SEED = sys.argv[3] if len(sys.argv) > 3 else "7"; W = OUT + "/toy"; w, h = 480, 560; f = 5.0 * h; os.makedirs(W, exist_ok=True); EX = HERE + "/example.json"; run = lambda *a: subprocess.run([sys.executable, HERE + "/run.py", SRC, W, EX, *a], check=True)
run("head", "toy", SEED); run("build", "toy"); FL = np.diag([1.0, -1, -1]); cam = {}
for name, yaw in (("left", -70), ("front", 0), ("right", 70)):
    a = np.radians(yaw); R = FL @ np.array([[np.cos(a), 0, np.sin(a)], [0, 1, 0], [-np.sin(a), 0, np.cos(a)]]); cam[name] = dict(R=R.tolist(), t=(np.array([0, 0, f / 2100]) - R @ [0, -0.02, -0.03]).tolist(), f=f, cx=w / 2, cy=h / 2, w=w, h=h); json.dump(cam[name], open("%s/toy_%s.json" % (W, name), "w"))
subprocess.run([sys.executable, "-I", HERE + "/gpu_lock.py", "--wait", "60", "--", os.environ.get("BLENDER", "C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"), "-b", "--factory-startup", "--disable-autoexec", "--python-exit-code", "1", "-P", HERE + "/render.py", "--", W, W + "/f", "toy_hair", json.dumps({"mode": "skin", "samples": 64, "backdrop": 1, "views": ["cam:%s/toy_%s.json" % (W, n) for n in cam]})], check=True)
z = np.load(W + "/toy_bald.npz"); v = z["v"].astype("f8"); t = K.tri(z["f"]); n = K.normals(v, t); L = z["lm"]; ear = (np.abs(v[:, 0]) > 0.066) & (v[:, 1] < 0.02) & (v[:, 1] > -0.07) & (v[:, 2] > -0.11) & (v[:, 2] < -0.04); C = json.load(open(EX)); C["views"] = []
for name, side in (("left", 1), ("front", 0), ("right", -1)):
    im = Image.open("%s/f/toy_hair_toy_%s.png" % (W, name)).convert("RGBA"); q = Image.new("RGBA", im.size, (205, 205, 205, 255)); q.alpha_composite(im); q.convert("RGB").save("%s/%s.png" % (OUT, name)); c = K.camera("%s/toy_%s.json" % (W, name)); uv = K.project(v, c)[0]; l = K.project(L, c)[0]; ends, pos, nn, seen = K.contour(v, t, n, c, K.depth(v, t, c)); p = pos.mean(1)[seen]; nn = nn[seen]; view = {"name": name, "image": name + ".png", "side": side, "ear_side": side or 1}
    if side:  # the free edge from the bridge of the nose to the chin, walked so that the backdrop lies on the left
        y = np.linspace(l[27, 1] + 2, l[8, 1] - 6, 20); e = np.array([(lambda r: r[np.argmin(side * r[:, 0])])(uv[np.abs(uv[:, 1] - k) < 1.5]) for k in y]); e = e[::-1] if side > 0 else e; s = v[:, 0] * side > 0; u = uv[ear & s]; view.update(rows=[int(y[0]), int(y[-1])], ear={"top": u[u[:, 1].argmin()].tolist(), "low": u[u[:, 1].argmax()].tolist()}, lines={"profile": {"p": e.tolist(), "r": 4}})
    else:  # jaw from ear to ear: the outline next to the jaw landmarks, neither neck nor lips
        g = l[1:16][np.argsort(-l[1:16, 0])]; o = K.unit(g - l[62]); e = []
        for q_, o_ in zip(g, o):
            i = np.where((nn @ o_ > 0.6) & (np.linalg.norm(p - q_, axis=1) < 12))[0]
            if len(i): e.append(p[i[np.linalg.norm(p[i] - q_, axis=1).argmin()]])
        view.update(rows=[0, 0], lines={"jaw": {"p": np.array(e).tolist(), "r": 4, "stiff": 1.0, "along": 8}})
    C["views"].append(view)
json.dump(C, open(OUT + "/config.json", "w"), indent=1); print("config", OUT + "/config.json", {v["name"]: {k: len(q["p"]) for k, q in v["lines"].items()} for v in C["views"]})
