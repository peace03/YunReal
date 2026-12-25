"""Phase I-1b captures and timings over the engine MCP.
   python -P i1b.py walk --exe player.exe --out dir [--garments a,b] [--tag outfit] [--cams CamFront,CamBack] [--at 60,150,...]
Every simulation step is followed by one rendered frame, so the cloth sees the walk as a game loop would."""
import argparse
import json
import os
import subprocess
import tempfile

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
SCENE = os.path.join(REPO, "samples", "skyline42", "skyline42_i1b_garment.yun.scene.json")


class Mcp:
    def __init__(self, exe, scene, w, h, validation):
        cmd = [exe, "--mcp", "--scene", scene, "--width", str(w), "--height", str(h)] + ([] if validation else ["--no-validation"])
        self.w, self.h, self.n = w, h, 0
        self.log = tempfile.TemporaryFile("w+", encoding="utf-8", errors="replace")
        self.p = subprocess.Popen(cmd, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                  text=True, encoding="utf-8", bufsize=1)
        self.rpc("initialize", {})

    def rpc(self, method, params):
        self.n += 1
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.n, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            self.log.seek(0)
            raise RuntimeError("player exited: " + self.log.read()[-3000:])
        return json.loads(line)

    def call(self, tool, **args):
        r = self.rpc("tools/call", {"name": tool, "arguments": args})
        if "error" in r or r["result"].get("isError"):
            raise RuntimeError(f"{tool}: {json.dumps(r, ensure_ascii=False)[:800]}")
        return json.loads(r["result"]["content"][0]["text"])

    def frame(self):
        self.call("sim.step", steps=1, fixed_dt=1 / 60)
        self.call("render.profile_frame", frames=1, warmup_frames=0)

    def shot(self, out, camera, frames=16):
        with tempfile.TemporaryDirectory(prefix="i1b_aov_") as d:
            self.call("render.capture_aov", camera_entity=camera, width=self.w, height=self.h, aovs=["lit"], output_dir=d, frames=frames)
            src = [f for f in os.listdir(d) if "lit" in f and f.endswith(".png")]
            os.replace(os.path.join(d, src[0]), out)

    def close(self):
        self.p.stdin.close()
        self.p.wait(60)
        self.log.seek(0)
        lines = [x for x in self.log.read().splitlines() if "validation" in x.lower() or "VUID" in x or "[warn" in x or "[err" in x]
        print("validation / warning lines:", len(lines), *lines[:6], sep="\n  ")


def staged(scene, cams, at, garments):
    """Scene copy with one camera per shot at its authored offset from where the character will be: moving a
    live camera with scene.patch rebuilds the entities, which restarts the walk and the cloth."""
    with open(scene, encoding="utf-8") as f:
        doc = json.load(f)
    by_id = {e["id"]: e["components"] for e in doc["entities"]}
    android = by_id["Android"]
    if garments is not None:
        android["SkinnedCharacter"]["garments"] = garments
    start = android["Transform"]["position"]
    for c in cams:
        for f in at:
            t, lens = by_id[c]["Transform"], by_id[c]["Camera"]
            feet = [start[0], start[1], start[2] + android["SkinnedCharacter"]["speed_mps"] * f / 60]
            doc["entities"].append({"id": f"{c}_{f}", "components": {
                "Transform": {**t, "position": [o + p for o, p in zip(t["position"], feet)]}, "Camera": {**lens, "primary": False}}})
    out = scene.replace(".yun.scene.json", f"_tmp{os.getpid()}.yun.scene.json")
    with open(out, "w", encoding="utf-8") as f:
        json.dump(doc, f)
    return out


def walk(a):
    at, cams, ms = [int(x) for x in a.at.split(",")], a.cams.split(","), []
    scene = staged(a.scene, cams, at, a.garments)
    try:
        m = Mcp(os.path.abspath(a.exe), scene, a.width, a.height, a.validation)
        for f in range(max(at) + 1):
            m.frame()
            st = m.call("character.status")
            c = st["list"][0]
            ms.append(c["garment_ms"])
            if f in at:
                print(f"frame {f} {c['state']} clip_time {c['clip_time']:.3f} z {c['position'][2]:.2f}")
                for cam in cams:
                    m.shot(os.path.join(a.out, f"i1b_{a.tag}_f{f:03d}_{cam[3:].lower()}.png"), f"{cam}_{f}")
        if a.validation:
            r = m.call("render.profile_frame", frames=1, warmup_frames=0)
            print({k: v for k, v in r.items() if k.startswith("validation")})
        m.close()
    finally:
        os.remove(scene)
    body = sorted(ms[5:])
    print(a.tag, "skipped", st["skipped"], st["skip_error"], "garments", c["garments"], "resets", c["garment_resets"],
          "garment_ms p50 %.2f p99 %.2f" % (body[len(body) // 2], body[len(body) * 99 // 100]), "load_ms %.0f" % st["load_ms"])


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["walk"])
    ap.add_argument("--exe", required=True)
    ap.add_argument("--scene", default=SCENE)
    ap.add_argument("--garments")
    ap.add_argument("--tag", default="outfit")
    ap.add_argument("--cams", default="CamFront,CamBack")
    ap.add_argument("--at", default="60,100,115,130")
    ap.add_argument("--width", type=int, default=1080)
    ap.add_argument("--height", type=int, default=1350)
    ap.add_argument("--validation", action="store_true")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    walk(args)
