"""Runs the uncanny valley head pipeline (docs: docs/research/uncanny-valley-head-modeling.md). Local data in, local data out: nothing in <work> belongs in the repository.
python run.py <face_source> <work> <config json> head <name> [seed]     control mesh without pictures: the mean head or an invented one
                                                 fit <name>             control mesh from the three pictures of "views" in the config
                                                 build <name> [fit]     finished head <name>_hair.npz from gnm_<name>.npz; "fit" adds the fine relief of the fitted pictures
                                                 check <name>           expressions, self-intersections -> mesh_check_<name>.json
                                                 render <name>          pictures in <work>/f
Python with numpy, scipy, pillow; "fit" also needs mediapipe, onnxruntime and <face_source>/david/normal.onnx. Blender: environment variable BLENDER or the default folder of 5.2."""
import json, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__)); SRC, W, CFG, CMD, NAME, *A = sys.argv[1:]; SRC, W = (os.path.abspath(p).replace("\\", "/") for p in (SRC, W)); C = json.load(open(CFG, encoding="utf8")); D = os.path.dirname(os.path.abspath(CFG)); os.makedirs(W + "/f", exist_ok=True)
BLENDER = os.environ.get("BLENDER", "C:/Program Files/Blender Foundation/Blender 5.2/blender.exe"); BL = [BLENDER, "-b", "--factory-startup", "--disable-autoexec", "--python-exit-code", "1", "-P"]


def do(cmd): print(">", os.path.basename(cmd[2]) if cmd[0] == sys.executable else " ".join(cmd[6:]), *(cmd[3:] if cmd[0] == sys.executable else []), flush=True); subprocess.run(cmd, check=True, stdout=sys.stdout, stderr=sys.stderr, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))


def py(script, *a): do([sys.executable, "-I", HERE + "/" + script, *map(str, a)])
def bl(script, *a): do([*BL, HERE + "/" + script, "--", *map(str, a)])
def gpu(*a): do([sys.executable, "-I", HERE + "/gpu_lock.py", "--wait", "60", "--", *BL, HERE + "/render.py", "--", W, W + "/f", *a])


def opts(key):
    p = "%s/opt_%s.json" % (W, key); json.dump(C.get(key, {}), open(p, "w")); return p


def build(n, relief=None):
    py("sculpt.py", SRC, W, "gnm_" + n, n + "_s", opts("sculpt")); s = n + "_s"
    if relief: py("normal_detail.py", W, s, n + "_d", relief, W + "/views.json", opts("detail")); s = n + "_d"
    bl("untangle.py", SRC, W, "gnm_" + n, s, n + "_u"); py("look.py", W, n + "_u", n + "_b", opts("look")); py("makeup.py", W, n + "_b", n + "_bald", opts("makeup")); bl("thickness.py", W, n + "_bald"); py("hair_layers.py", W, n + "_bald", n + "_hair", opts("hair"))


def cams(n, names, **o): gpu(n, json.dumps({"mode": "skin", "samples": 48, "views": ["cam:%s/%s.json" % (W, c) for c in names], **o}))


def fit(n):
    from PIL import Image
    V = []; MJ, CJ, VJ, MAP = W + "/marks.json", W + "/contours.json", W + "/views.json", W + "/mp_gnm.npz"; marks = {}
    for v in C["views"]:  # name, image, side, ear_side, rows, ear, lines, crops: see the guide
        img = os.path.join(D, v["image"]); k = v["name"]; Image.open(img).convert("RGB").save("%s/ref_%s.png" % (W, k)); py("landmarks.py", W, SRC, "detect", "ref_%s.png" % k, "lm_%s.npy" % k)
        V.append({**{q: v[q] for q in ("name", "side", "ear_side", "rows", "ear") if q in v}, "image": "%s/ref_%s.png" % (W, k), "landmarks": "%s/lm_%s.npy" % (W, k), "bias": None}); marks[k] = {"image": "ref_%s.png" % k, "normals": "nr_%s.npy" % k, "lines": v["lines"]}
        py("normals_david.py", SRC + "/david/normal.onnx", V[-1]["image"], "%s/nr_%s.npy" % (W, k), *[",".join(map(str, c)) for c in v.get("crops", [])])
    json.dump(V, open(VJ, "w")); json.dump(marks, open(MJ, "w")); py("contour_snap.py", W, MJ, CJ, W + "/snap.png"); F = C.get("focal_px") or 5 * Image.open(V[0]["image"]).height; names = [v["name"] for v in V]
    # where the detector sees its 468 points on this topology
    py("gnm_head.py", SRC, W, "mean"); build("mean"); py("landmarks.py", W, SRC, "views"); cams("mean_hair", ["k%d" % i for i in range(10)])
    for i in range(10): os.replace("%s/f/mean_hair_k%d.png" % (W, i), "%s/f/mean_bald_k%d.png" % (W, i))
    py("landmarks.py", W, SRC, "map", "mean_bald", W + "/f")
    # start inside the shape space of the model, twice: the second time with the detector's own error taken off
    for r in range(2):
        py("gnm_multiview.py", SRC, W, VJ, MAP, W + "/solution.npz", json.dumps({**C.get("multiview", {}), "f": F})); py("gnm_head.py", SRC, W, "start", W + "/solution.npz", *([C["outer_corners_mm"]] if C.get("outer_corners_mm") else [])); build("start")
        py("gnm_mv_eval.py", W, SRC, "pose", "start_hair", VJ, MAP, F); cams("start_hair", ["cam_start_hair_" + k for k in names]); py("gnm_mv_eval.py", W, SRC, "measure", "start_hair", VJ, MAP, W + "/f")
        for v in V: v["bias"] = "%s/bias_start_hair_%s.npy" % (W, v["name"])
        json.dump(V, open(VJ, "w"))
    # then every vertex moves freely; torn eye sockets are mended
    py("gnm_vertex_fit.py", SRC, W, "start_b.npz", "gnm_start.npz", "start_hair", VJ, MAP, CJ, "gnm_free.npz", opts("fit")); py("gnm_mend.py", W, "gnm_start.npz", "gnm_free.npz", "gnm_%s.npz" % n)


def check(n):
    py("expr_test.py", SRC, W, n + "_bald", "gnm_%s.npz" % n, n + "_x"); x = n + "_x_"
    for p in ("blink", "pucker"): bl("untangle.py", SRC, W, "gnm_" + n, x + p, x + p + "c")
    bl("mesh_check.py", W, "%s/mesh_check_%s.json" % (W, n), *["%s:%s_s" % (h, n) for h in (n + "_bald", *(x + p for p in ("open", "smile", "blink", "blinkc", "pucker", "puckerc")))])


if CMD == "head": py("gnm_head.py", SRC, W, NAME, *A)
elif CMD == "fit": fit(NAME)
elif CMD == "build": build(NAME, "free" if "fit" in A else None)
elif CMD == "check": check(NAME)
elif CMD == "render":
    gpu(NAME + "_bald", json.dumps({"mode": "clay", "size": [640, 800], "samples": 32, "views": ["front", "q45", "side"], "tag": "_clay"})); gpu(NAME + "_hair", json.dumps({"mode": "skin", "size": [960, 1200], "samples": 96, "grain": 0.4, "light": "three", "views": ["face", "q45", "side"]}))
else: sys.exit(__doc__)
