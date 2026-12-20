# Item 202: one `yunreal_player --mcp` session with extra player flags (e.g. --rt-gi), driven from
# Python. Used by char_bench.py, capture_shots.py and bit_identity.py. Run from anywhere; the player
# runs with the repo as cwd (shaders resolve from the source tree).
import json
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
NEW_EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")


class Session:
    def __init__(self, scene, exe=NEW_EXE, width=1920, height=1080, flags=(), log=None):
        cmd = [exe, "--mcp", "--scene", scene, "--width", str(width), "--height", str(height), *flags]
        self.log = open(log or os.devnull, "w", encoding="utf-8", errors="replace")
        self.p = subprocess.Popen(cmd, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                  text=True, encoding="utf-8", bufsize=1)
        self.i = 0
        self._rpc("initialize", {})

    def _rpc(self, method, params):
        self.i += 1
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.i, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError("player exited (see log)")
        return json.loads(line)

    def call(self, tool, **args):
        r = self._rpc("tools/call", {"name": tool, "arguments": args})
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "")
        if res.get("isError", True):
            raise RuntimeError(f"{tool}: {text or r.get('error')}")
        try:
            return json.loads(text)
        except json.JSONDecodeError:
            return text

    def close(self):
        try:
            self.p.stdin.close()
            self.p.wait(timeout=120)
        finally:
            self.log.close()
