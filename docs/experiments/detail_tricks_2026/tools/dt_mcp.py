# Minimal MCP session driver for the item 176 detail-trick experiments (measurement / capture only).
#   python -P dt_mcp.py <steps.json> [--exe <player>] [--cwd <checkout>] [--var KEY=VALUE ...] [--validation]
# steps.json: [{"tool": "scene.load", "args": {...}}, ...]; "$REPO" in string args becomes this checkout,
# "$KEY" every --var KEY=VALUE (e.g. $WHO = base / new for A/B captures).
# Prints one line per call: tool name and the (truncated) result text.
import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))


VARS = {}


def expand(v):
    if isinstance(v, str):
        v = v.replace("$REPO", REPO.replace("\\", "/"))
        for k, x in VARS.items():
            v = v.replace("$" + k, x)
        return v
    if isinstance(v, list):
        return [expand(x) for x in v]
    if isinstance(v, dict):
        return {k: expand(x) for k, x in v.items()}
    return v


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("steps")
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe"))
    ap.add_argument("--cwd", default=REPO)
    ap.add_argument("--width", type=int, default=1920)
    ap.add_argument("--height", type=int, default=1080)
    ap.add_argument("--validation", action="store_true")
    ap.add_argument("--scene", default="")
    ap.add_argument("--log", default="")
    ap.add_argument("--var", action="append", default=[])
    a = ap.parse_args()
    for kv in a.var:
        k, _, x = kv.partition("=")
        VARS[k] = x
    with open(a.steps, encoding="utf-8") as f:
        steps = expand(json.load(f))
    cmd = [a.exe, "--mcp", "--width", str(a.width), "--height", str(a.height)]
    if a.scene:
        cmd += ["--scene", os.path.abspath(a.scene)]
    if not a.validation:
        cmd.append("--no-validation")
    log = open(a.log, "a", encoding="utf-8", errors="replace") if a.log else subprocess.DEVNULL
    p = subprocess.Popen(cmd, cwd=a.cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, text=True,
                         encoding="utf-8", bufsize=1)
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {}}) + "\n")
    p.stdin.flush()
    p.stdout.readline()
    ok = True
    for i, st in enumerate(steps, 1):
        p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": i, "method": "tools/call",
                                  "params": {"name": st["tool"], "arguments": st.get("args", {})}}) + "\n")
        p.stdin.flush()
        line = p.stdout.readline()
        if not line:
            print(f"{st['tool']}: player exited")
            ok = False
            break
        r = json.loads(line)
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "") if res else json.dumps(r.get("error"))
        err = (not res) or res.get("isError")
        print(f"{'ERR ' if err else ''}{st['tool']}: {text[:st.get('print', 200)]}", flush=True)
        ok = ok and not err
    p.stdin.close()
    p.wait(timeout=120)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
