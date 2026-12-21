# Item 213 (Phase E3): one `yunreal_player --mcp` session as a Python object (cwd selectable, so a
# baseline player can run against its own shaders folder).
import json
import os
import subprocess
import time

HERE = os.path.dirname(os.path.abspath(__file__))
E3 = os.path.dirname(HERE)  # docs/experiments/phase_e3
REPO = os.path.abspath(os.path.join(E3, "..", "..", ".."))
PLAYER = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")


class Session:
    def __init__(self, scene, log, exe=PLAYER, cwd=REPO, width=1920, height=1080, validation=True, env=None):
        os.makedirs(os.path.dirname(log), exist_ok=True)
        cmd = [exe, "--mcp", "--scene", scene, "--width", str(width), "--height", str(height)]
        if not validation:
            cmd.append("--no-validation")
        self.log_path = log
        self._log = open(log, "w", encoding="utf-8", errors="replace")
        self._p = subprocess.Popen(cmd, cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self._log,
                                   text=True, encoding="utf-8", bufsize=1, env=env)
        self._id = 0
        self._rpc("initialize", {})

    def _rpc(self, method, params):
        self._id += 1
        self._p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self._id, "method": method, "params": params}) + "\n")
        self._p.stdin.flush()
        line = self._p.stdout.readline()
        if not line:
            raise RuntimeError(f"player exited (see {self.log_path})")
        return json.loads(line)

    def call(self, tool, args=None, check=True):
        t0 = time.time()
        r = self._rpc("tools/call", {"name": tool, "arguments": args or {}})
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "") if res else json.dumps(r.get("error"))
        err = res.get("isError", True) if res else True
        print(f"  {tool} {'ERROR' if err else 'ok'} {time.time() - t0:.1f}s :: {text[:160]}", flush=True)
        if err and check:
            raise RuntimeError(f"{tool}: {text[:400]}")
        try:
            return json.loads(text)
        except ValueError:
            return text

    def close(self):
        try:
            self._p.stdin.close()
            self._p.wait(timeout=120)
        finally:
            self._log.close()

    def validation_errors(self):
        with open(self.log_path, encoding="utf-8", errors="replace") as f:
            return sum(1 for line in f if "VUID" in line or "Validation Error" in line)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
