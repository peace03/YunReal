# Phase G4-c capture / timing driver (measurement only): one yunreal_player --mcp session per case.
#   python -P g4c_run.py <cases.json> --out <dir> [--exe <player>] [--cwd <dir with shaders/>] [--only a,b]
#                        [--jobs N] [--no-validation]
# cases.json: [{"name", "scene", "flags": [...], "steps": [{"tool","args"}], "frames": 60, "aovs": ["lit"],
#               "camera": "", "profile": 0, "width": 1920, "height": 1080}]
# "profile": N adds render.profile_frame over N frames (use --jobs 1 for timings; captures may overlap).
# Writes <out>/<name>.png and <out>/results.json (validation errors, GPU / frame ms, pass times).
import argparse
import json
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")


def run_case(c, a):
    name = c["name"]
    tmp = os.path.join(a.out, "_" + name)
    os.makedirs(tmp, exist_ok=True)
    w, h = c.get("width", 1920), c.get("height", 1080)
    cmd = [a.exe, "--mcp", "--scene", os.path.join(REPO, c["scene"]), "--width", str(w), "--height", str(h)] + c.get("flags", [])
    if a.no_validation:
        cmd.append("--no-validation")
    log = open(os.path.join(a.out, name + ".log"), "w", encoding="utf-8", errors="replace")
    p = subprocess.Popen(cmd, cwd=a.cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, text=True, encoding="utf-8")
    n = 0

    def call(tool, args):
        nonlocal n
        n += 1
        p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": n, "method": "tools/call", "params": {"name": tool, "arguments": args}}) + "\n")
        p.stdin.flush()
        line = p.stdout.readline()
        if not line:
            raise RuntimeError(f"{name}: player exited (code {p.wait()}) at {tool}")
        r = json.loads(line)
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "")
        if not res or res.get("isError"):
            raise RuntimeError(f"{name}: {tool}: {text or r.get('error')}")
        try:
            return json.loads(text)
        except ValueError:
            return text

    out = {"name": name, "scene": c["scene"], "flags": c.get("flags", []), "size": [w, h]}
    try:
        for s in c.get("steps", []):
            call(s["tool"], s["args"])
        cam = {"camera_entity": c["camera"]} if c.get("camera") else {}
        if c.get("aovs", ["lit"]):
            call("render.capture_aov", {"width": w, "height": h, "aovs": c.get("aovs", ["lit"]), "output_dir": tmp,
                                        "frames": c.get("frames", 60), **cam})
            for aov in c.get("aovs", ["lit"]):
                src = os.path.join(tmp, aov + ".png")
                shutil.move(src, os.path.join(a.out, name + ("" if aov == "lit" else "_" + aov) + ".png"))
        if c.get("profile"):
            call("render.profile_frame", {"frames": c.get("warmup", 120), **cam})
            r = call("render.profile_frame", {"frames": c["profile"], **cam})
            out["report"] = r
        r = call("render.profile_frame", {"frames": 1})
        out["validation_errors"] = r.get("validation_errors")
        out["validation_layer_active"] = r.get("validation_layer_active")
        out["last"] = r
    except Exception as e:  # noqa: BLE001 - reported per case
        out["error"] = str(e)
    try:
        p.stdin.close()
        p.wait(timeout=60)
    except Exception:  # noqa: BLE001
        p.kill()
    log.close()
    shutil.rmtree(tmp, ignore_errors=True)
    r = out.get("report") or out.get("last") or {}
    print(f"{name:34s} {'ERR ' + out['error'] if 'error' in out else 'ok'} val={out.get('validation_errors')} "
          f"layer={out.get('validation_layer_active')} gpu={r.get('total_gpu_ms')} p50={r.get('p50_ms')}", flush=True)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cases")
    ap.add_argument("--out", required=True)
    ap.add_argument("--exe", default=EXE)
    ap.add_argument("--cwd", default=REPO)
    ap.add_argument("--only", default="")
    ap.add_argument("--jobs", type=int, default=1)
    ap.add_argument("--no-validation", action="store_true")
    a = ap.parse_args()
    a.out = os.path.abspath(a.out)
    os.makedirs(a.out, exist_ok=True)
    cases = json.load(open(a.cases, encoding="utf-8"))
    if a.only:
        keep = a.only.split(",")
        cases = [c for c in cases if c["name"] in keep]
    with ThreadPoolExecutor(a.jobs) as ex:
        res = list(ex.map(lambda c: run_case(c, a), cases))
    json.dump(res, open(os.path.join(a.out, "results.json"), "w", encoding="utf-8"), indent=1)
    return 1 if any("error" in r or r.get("validation_errors") for r in res) else 0


if __name__ == "__main__":
    sys.exit(main())
