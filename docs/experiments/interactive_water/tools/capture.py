"""파문 켬/끔 비교 캡처와 짧은 영상(GIF·WebP), 패스별 GPU 시간.

  python -P docs/experiments/interactive_water/tools/capture.py clip  <pond|flooded|pond_splash|flooded_splash> <off|on> [--camera cam] [--frames 90]
  python -P docs/experiments/interactive_water/tools/capture.py join  <pond|flooded> [--camera cam]
  (--camera dolly: 옆으로 2 m/s로 움직이는 카메라, 마지막 장은 cam과 같은 자리)
  python -P docs/experiments/interactive_water/tools/capture.py gpu   <pond|flooded> [--grids 512x16,384x12,...]

clip은 헤드리스 플레이어(MCP)로 시뮬레이션 2스텝마다 한 장(30 fps)을 저장한다. 결과는
%LOCALAPPDATA%/YunReal/water_shots, 중간 PNG는 out/(git 제외)에 둔다.
"""
import argparse
import json
import os
import statistics
import subprocess
import time
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT.parents[2]
OUT = ROOT / "out"
SHOTS = Path(os.environ["LOCALAPPDATA"]) / "YunReal" / "water_shots"
EXE = REPO / "build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe"


class Player:
    def __init__(self, scene, tag, size=(1280, 720), exe=EXE, cwd=REPO, validation=True):
        env = dict(os.environ)
        sdk = sorted((Path(os.environ["LOCALAPPDATA"]) / "YunReal/VulkanSDK").glob("*/Bin"))
        if sdk:
            env.update(VULKAN_SDK=str(sdk[-1].parent), VK_ADD_LAYER_PATH=str(sdk[-1]))
        OUT.mkdir(parents=True, exist_ok=True)
        self.log_path = OUT / f"{tag}.log"
        self.log = open(self.log_path, "w", encoding="utf-8", errors="replace")
        cmd = [str(exe), "--mcp", "--scene", str(scene), "--width", str(size[0]), "--height", str(size[1])]
        self.p = subprocess.Popen(cmd + ([] if validation else ["--no-validation"]), cwd=cwd, env=env, stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=self.log, text=True, encoding="utf-8", bufsize=1,
                                  creationflags=subprocess.CREATE_NO_WINDOW)
        self.n = 0
        self.rpc("initialize", {})

    def rpc(self, method, params):
        self.n += 1
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.n, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError(f"player exited, see {self.log_path}")
        return json.loads(line)

    def call(self, tool, **args):
        r = self.rpc("tools/call", {"name": tool, "arguments": args}).get("result") or {}
        text = (r.get("content") or [{}])[0].get("text", "")
        if r.get("isError", True):
            raise RuntimeError(f"{tool}: {text}")
        return json.loads(text)

    def close(self):
        self.p.stdin.close()
        self.p.wait(timeout=120)
        self.log.close()
        text = self.log_path.read_text(encoding="utf-8", errors="replace")
        return text.count("Validation Error") + text.count("VUID-")


def scene_file(name, dolly=0, **water):
    """The scene with WaterSurface overrides on the body that has ripples, next to the original.
    dolly: adds cameras d000.. that slide 4 m sideways (2 m/s at 30 fps) and end at the "cam" pose."""
    src = ROOT / "scenes" / f"{name}.yun.scene.json"
    scene = json.loads(src.read_text(encoding="utf-8"))
    for e in scene["entities"]:
        w = e["components"].get("WaterSurface")
        if w and w.get("ripple_strength", 0) > 0:
            w.update(water)
    cam = next(e for e in scene["entities"] if e["id"] == "cam")
    for i in range(dolly):
        e = json.loads(json.dumps(cam))
        e["id"] = f"d{i:03d}"
        e["components"]["Transform"]["position"][0] -= 4.0 * (dolly - 1 - i) / 59
        e["components"]["Camera"]["primary"] = False
        scene["entities"].append(e)
    path = src.with_name(f"_tmp_{name}_{os.getpid()}.yun.scene.json")
    path.write_text(json.dumps(scene), encoding="utf-8")
    return path


# What "off" switches off: the *_splash scenes compare splashes and meniscus with the ripples on.
OFF = ({"ripple_strength": 0.0}, {"splash_strength": 0.0, "meniscus_strength": 0.0})


def rel(p):
    return Path(p).relative_to(REPO).as_posix()


def clip(a):
    scene = scene_file(a.scene, a.frames if a.camera == "dolly" else 0, **({} if a.state == "on" else OFF[a.scene.endswith("_splash")]))
    tag = f"{a.scene}_{a.camera}_{a.state}"
    folder = OUT / tag
    folder.mkdir(parents=True, exist_ok=True)
    for old in folder.glob("*.png"):
        old.unlink()
    t0 = time.time()
    player = Player(rel(scene), tag)
    try:
        player.call("scene.prewarm", frames=2)
        if a.skip:
            player.call("sim.step", steps=a.skip)
        for i in range(a.frames):
            player.call("sim.step", steps=a.steps)
            r = player.call("render.capture_aov", width=1280, height=720, aovs=["lit"], frames=a.taa, 
                            camera_entity=f"d{i:03d}" if a.camera == "dolly" else a.camera,
                            output_dir=rel(folder / "raw"))
            newest = max((folder / "raw").glob("*.png"), key=lambda p: p.stat().st_mtime)
            newest.replace(folder / f"{i:03d}.png")
    finally:
        errors = player.close()
        scene.unlink()
    print(f"{tag}: {a.frames} frames, {time.time() - t0:.0f} s, validation errors {errors}")


def join(a):
    SHOTS.mkdir(parents=True, exist_ok=True)
    off, on = (sorted((OUT / f"{a.scene}_{a.camera}_{s}").glob("*.png")) for s in ("off", "on"))
    pairs = list(zip(off, on))
    frames = []
    for p, q in pairs:
        w, h = 800, 450
        sheet = Image.new("RGB", (2 * w + 6, h), "white")
        for k, path in enumerate((p, q)):
            sheet.paste(Image.open(path).convert("RGB").resize((w, h), Image.LANCZOS), (k * (w + 6), 0))
        d = ImageDraw.Draw(sheet)
        for k, text in enumerate(((("splash off", "splash on") if a.scene.endswith("_splash") else ("ripples off", "ripples on")))):
            d.rectangle((k * (w + 6) + 8, 8, k * (w + 6) + 96, 26), fill="black")
            d.text((k * (w + 6) + 14, 11), text, fill="white")
        frames.append(sheet)
    base = SHOTS / f"{a.scene}_{a.camera}_off_on"
    frames[0].save(base.with_suffix(".webp"), save_all=True, append_images=frames[1:], duration=33, loop=0, quality=82, method=2)
    picks = [int(i) for i in a.picks.split(",")] if a.picks else [int(len(frames) * t) for t in (0.3, 0.45, 0.65, 0.9)]
    sheet = Image.new("RGB", (frames[0].width, (frames[0].height + 6) * len(picks)), "white")
    for k, i in enumerate(picks):
        sheet.paste(frames[i], (0, k * (frames[0].height + 6)))
    sheet.save(f"{base}_sheet.jpg", quality=90)
    for s, files in (("off", off), ("on", on)):
        Image.open(files[picks[2]]).convert("RGB").save(SHOTS / f"{a.scene}_{a.camera}_{s}_1280.png")
    print(base, len(frames))


def gpu(a):
    """Median GPU ms of the water passes at 1080p while things move, per grid size (0 = ripples off);
    the *_splash scenes per feature instead (nothing, ripples only, with meniscus, with splashes, all).
    Runs the hidden test "[ripple_gpu]" (the MCP profiler measures a frame without simulation time)."""
    rows = []
    OUT.mkdir(parents=True, exist_ok=True)
    if a.scene.endswith("_splash"):
        states = {"none": {**OFF[0], **OFF[1]}, "ripples": OFF[1], "meniscus": {"splash_strength": 0.0}, "splash": {"meniscus_strength": 0.0}, "all": {}}
    else:
        states = {}
        for grid in a.grids.split(","):
            side, area = (int(v) for v in grid.split("x"))
            states[grid] = {"ripple_strength": 0.0} if side == 0 else {"ripple_resolution": side, "ripple_area_m": float(area)}
    for grid, water in states.items():
        scene = scene_file(a.scene, **water)
        result = OUT / f"gpu_{a.scene}_{grid}.json"
        clock = subprocess.Popen(["nvidia-smi", "--query-gpu=clocks.gr,utilization.gpu", "--format=csv,noheader,nounits", "-lms", "500"],
                                 stdout=subprocess.PIPE, text=True, creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            subprocess.run([str(REPO / a.tests), "[ripple_gpu]"], cwd=REPO, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                           env=dict(os.environ, YR_RIPPLE_SCENE=str(scene), YR_RIPPLE_JSON=str(result)))
        finally:
            clock.terminate()
            scene.unlink()
        mhz = [int(line.split(",")[0]) for line in clock.stdout.read().split("\n") if "," in line]
        got = json.loads(result.read_text(encoding="utf-8"))
        row = {"grid": grid, "gpu_mhz": statistics.median(mhz[len(mhz) // 2:])}
        row.update({k: got[k] for k in sorted(got) if "ripple" in k or "splash" in k or k in ("total", "pbr_water", "pbr_water_wet", "pbr_deferred_lighting")})
        rows.append(row)
        print(json.dumps(row), flush=True)
    (OUT / f"gpu_{a.scene}.json").write_text(json.dumps(rows, indent=1), encoding="utf-8")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name, fn in (("clip", clip), ("join", join), ("gpu", gpu)):
        p = sub.add_parser(name)
        p.set_defaults(fn=fn)
        p.add_argument("scene")
        if name == "clip":
            p.add_argument("state", choices=("off", "on"))
            p.add_argument("--frames", type=int, default=90)
            p.add_argument("--taa", type=int, default=8)
            p.add_argument("--skip", type=int, default=0, help="simulation steps before the first frame")
            p.add_argument("--steps", type=int, default=2, help="simulation steps per frame")
        p.add_argument("--camera", default="cam")
        p.add_argument("--picks", default="", help="join: the four frames of the still sheet")
        p.add_argument("--grids", default="0x16,256x16,384x16,512x16,768x16")
        p.add_argument("--tests", default="build/windows-msvc-release/tests/unit/runtime/yr_runtime_tests.exe")
    args = ap.parse_args()
    args.fn(args)
