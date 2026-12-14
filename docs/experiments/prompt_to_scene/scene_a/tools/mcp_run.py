# Minimal MCP stdio driver for `yunreal_player --mcp`: runs a list of tool calls in one session.
#   python mcp_run.py <steps.json> [--exe <player.exe>] [--scene <scene>] [--log <stderr log>]
# steps.json: [{"tool": "scene.load", "args": {...}}, ...]. Prints each result (truncated).
import argparse
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SCENE_DIR = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(SCENE_DIR, "..", "..", "..", ".."))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("steps")
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player",
                                                  "yunreal_player.exe"))
    ap.add_argument("--scene", default=os.path.join(SCENE_DIR, "forest_cabin.yun.scene.json"))
    ap.add_argument("--log", default=os.path.join(SCENE_DIR, "out", "mcp_stderr.log"))
    ap.add_argument("--width", default="1920")
    ap.add_argument("--height", default="1080")
    ap.add_argument("--max-chars", type=int, default=1500)
    ap.add_argument("--no-validation", action="store_true")
    a = ap.parse_args()
    with open(a.steps, encoding="utf-8") as f:
        steps = json.load(f)
    os.makedirs(os.path.dirname(a.log), exist_ok=True)
    cmd = [a.exe, "--mcp", "--scene", a.scene, "--width", a.width, "--height", a.height]
    if a.no_validation:
        cmd.append("--no-validation")
    log = open(a.log, "w", encoding="utf-8", errors="replace")
    t0 = time.time()
    p = subprocess.Popen(cmd, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                         text=True, encoding="utf-8", bufsize=1)

    def rpc(i, method, params):
        p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": i, "method": method, "params": params}) + "\n")
        p.stdin.flush()
        line = p.stdout.readline()
        if not line:
            raise RuntimeError("player exited (see log)")
        return json.loads(line)

    rpc(0, "initialize", {})
    results = []
    for i, st in enumerate(steps, 1):
        ts = time.time()
        r = rpc(i, "tools/call", {"name": st["tool"], "arguments": st.get("args", {})})
        res = r.get("result", {})
        text = res.get("content", [{}])[0].get("text", "") if res else json.dumps(r.get("error"))
        err = res.get("isError", True) if res else True
        dt = time.time() - ts
        print(f"[{i}] {st['tool']} {'ERROR' if err else 'ok'} {dt:.1f}s :: {text[:a.max_chars]}", flush=True)
        results.append({"tool": st["tool"], "error": err, "seconds": round(dt, 2), "text": text})
        if err and st.get("stop_on_error", True):
            break
    p.stdin.close()
    p.wait(timeout=120)
    log.close()
    out = os.path.join(os.path.dirname(a.log), os.path.splitext(os.path.basename(a.steps))[0] + ".results.json")
    with open(out, "w", encoding="utf-8") as f:
        json.dump(results, f, indent=1)
    print(f"total {time.time() - t0:.1f}s, exit {p.returncode}")


if __name__ == "__main__":
    sys.exit(main())
