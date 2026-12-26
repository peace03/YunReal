# 0 px check, on/off captures and GPU cost of per_instance_variation through the engine MCP.
#   python -P verify.py <base_shader_root> <out_dir>
# base_shader_root holds the origin/main `shaders/` folder (the player finds shaders from its cwd).
# The scene folder is copied to <out_dir> first, so material.write never touches the repository.
import json, os, shutil, statistics, sys

from PIL import Image, ImageChops

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "scripts"))
import perf_gate  # noqa: E402

base_root, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
scene_dir = os.path.join(out, "scene")
shutil.copytree(os.path.join(HERE, "scene"), scene_dir, dirs_exist_ok=True)
scene = os.path.join(scene_dir, "variation.yun.scene.json")


def run(cwd, tag, validation, strengths, profile):
    pl = perf_gate.Player(perf_gate.DEFAULT_EXE, cwd, scene, 1920, 1080, validation, os.path.join(out, tag + ".log"))
    result = {}
    try:
        pl.call("scene.load", {"scene_path": scene})
        for s in strengths:
            for name in ("plank", "window", "post"):
                pl.call("material.write", {"material_path": f"materials/{name}.yun.mat.json",
                                           "per_instance_variation": s})
            shot = os.path.join(out, f"{tag}_{s}")
            reply = json.loads(pl.call("render.capture_aov", {"width": 1920, "height": 1080, "frames": 16,
                                                            "aovs": ["lit", "albedo"], "output_dir": shot}))
            entry = {"dir": shot, "reply": reply}
            if profile:
                entry["profile"] = json.loads(pl.call("render.profile_frame", {"frames": 300, "warmup_frames": 600}))
            result[s] = entry
    finally:
        pl.close()
    return result


def pngs(folder):
    return sorted(os.path.join(r, f) for r, _, fs in os.walk(folder) for f in fs if f.endswith(".png"))


def differing_pixels(a, b):
    pairs = list(zip(pngs(a), pngs(b)))
    assert pairs and len(pngs(a)) == len(pngs(b)), (a, b)
    counts = {}
    for x, y in pairs:
        assert os.path.basename(x) == os.path.basename(y)
        d = ImageChops.difference(Image.open(x).convert("RGB"), Image.open(y).convert("RGB"))
        r, g, bl = d.split()
        mask = ImageChops.lighter(ImageChops.lighter(r, g), bl)
        counts[os.path.basename(x)] = mask.width * mask.height - mask.histogram()[0]
    return counts


base = run(base_root, "base", False, [0], False)
off = run(REPO, "new", False, [0], False)
print("0px base(main shaders) vs new(off):", differing_pixels(base[0]["dir"], off[0]["dir"]))
valid = run(REPO, "valid", True, [0.6], True)
print("validation_errors:", valid[0.6]["profile"].get("validation_errors"))
costs = {0: [], 0.6: []}
for i in range(3):  # alternate the order so clock drift cancels
    for s in ((0, 0.6) if i % 2 == 0 else (0.6, 0)):
        r = run(REPO, f"cost{i}_{s}", False, [s], True)
        costs[s].append(r[s]["profile"])
on = run(REPO, "on", False, [0.6], False)
print("off vs on:", differing_pixels(off[0]["dir"], on[0.6]["dir"]))
with open(os.path.join(out, "costs.json"), "w") as f:
    json.dump(costs, f, indent=1)
for s, ps in costs.items():
    med = {k: statistics.median(p[k] for p in ps) for k in ("p50_ms", "p99_ms", "total_gpu_ms")}
    names = [t["pass_name"] for t in ps[0]["passes"] if "gbuffer" in t["pass_name"]]
    for n in names:
        med[n] = statistics.median(t["gpu_time_ms"] for p in ps for t in p["passes"] if t["pass_name"] == n)
    print("strength", s, med)
