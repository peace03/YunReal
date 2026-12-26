#!/usr/bin/env python3
"""Self-test for scripts/update_engine.ps1: real git, a temporary local bare repository, stub build / run scripts.

  python -B scripts/update_engine_selftest.py

Nothing opens a window: the "editor" that is relaunched is a script that writes its arguments to a file.
Exit: 0 ok, 1 failure, 77 skipped (no git or not Windows).
"""
from __future__ import annotations

import concurrent.futures
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import traceback

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
NO_WINDOW = 0x08000000
EXE = os.path.join("build", "windows-msvc-release", "apps", "yunreal_editor", "yunreal_editor.exe")

# Stub build: writes the "executable" from the sources; a source with the word BROKEN damages it and fails.
BUILD_STUB = r"""param([string]$Preset)
$root = Split-Path -Parent $PSScriptRoot
$dir = Join-Path $root "build\$Preset\apps\yunreal_editor"
New-Item -ItemType Directory -Force $dir | Out-Null
$src = (Get-Content -Raw (Join-Path $root "engine.txt")).Trim()
if ($src -match "BROKEN") {
    Remove-Item (Join-Path $dir "yunreal_editor.exe")
    Set-Content (Join-Path $dir "half_linked.exe") "junk"
    [Console]::Error.WriteLine("error C2143: syntax error"); exit 3
}
Set-Content (Join-Path $dir "yunreal_editor.exe") "exe $src"
"""
RUN_STUB = r"""$root = Split-Path -Parent $PSScriptRoot
ConvertTo-Json @{ exe = "PYTHON"; args = @((Join-Path $root "build\relaunch.py")) + $args } -Compress
"""
RELAUNCH_STUB = "import json, sys\nopen(__file__ + '.json', 'w', encoding='utf-8').write(json.dumps(sys.argv[1:]))\n"
SYNC_STUB = "@echo off\r\necho %*>\"%~dp0build\\sync.txt\"\r\n"


def git(cwd, *args):
    env = dict(os.environ, GIT_TERMINAL_PROMPT="0", GIT_CONFIG_NOSYSTEM="1")
    return subprocess.run(["git", "-c", "user.name=test", "-c", "user.email=test@example.invalid", "-c",
                           "core.autocrlf=false", *args], cwd=cwd, env=env, check=True, capture_output=True,
                          creationflags=NO_WINDOW).stdout.decode("utf-8").strip()


def write(path, text, encoding="utf-8"):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding=encoding, newline="") as f:
        f.write(text)


def read(path):
    with open(path, encoding="utf-8-sig") as f:
        return f.read()


class Sandbox:
    """bare origin + publisher clone + the engine clone under test (Hangul and a space in its path)."""

    def __init__(self, tmp, template=None):
        self.origin, self.pub, self.engine = (os.path.join(tmp, d) for d in ("origin.git", "pub", "엔진 폴더"))
        if template:  # copying is much faster than the git calls below
            shutil.copytree(template, tmp, dirs_exist_ok=True)
            for clone in (self.pub, self.engine):
                git(clone, "remote", "set-url", "origin", self.origin)
            self.old = self.head()
            return
        git(tmp, "init", "-q", "--bare", "-b", "main", self.origin)
        git(tmp, "clone", "-q", self.origin, self.pub)
        git(self.pub, "checkout", "-q", "-B", "main")
        os.makedirs(os.path.join(self.pub, "scripts"))
        shutil.copy(os.path.join(REPO, "scripts", "update_engine.ps1"), os.path.join(self.pub, "scripts"))
        write(os.path.join(self.pub, "scripts", "vulkan_env.ps1"), "")  # the real one probes the GPU
        write(os.path.join(self.pub, "scripts", "build.ps1"), BUILD_STUB)
        write(os.path.join(self.pub, "scripts", "run.ps1"), RUN_STUB.replace("PYTHON", sys.executable), "utf-8-sig")
        write(os.path.join(self.pub, "yunreal.cmd"), SYNC_STUB)
        write(os.path.join(self.pub, ".gitignore"), "build/\n")
        self.publish("v1", first=True)
        git(tmp, "clone", "-q", self.origin, self.engine)
        git(self.engine, "config", "core.autocrlf", "false")  # the same line ends for the script and this test
        write(os.path.join(self.engine, EXE), "exe v1 original")
        write(os.path.join(self.engine, "build", "relaunch.py"), RELAUNCH_STUB)
        self.old = git(self.engine, "rev-parse", "HEAD")

    def publish(self, text, first=False):
        write(os.path.join(self.pub, "engine.txt"), text + "\n")
        git(self.pub, "add", "-A")
        git(self.pub, "commit", "-q", "-m", "init" if first else f"feat: {text}")
        git(self.pub, "push", "-q", "origin", "main")

    def update(self, *extra):
        r = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File",
                            os.path.join(self.engine, "scripts", "update_engine.ps1"), "-Headless", *extra],
                           capture_output=True, stdin=subprocess.DEVNULL, timeout=120, creationflags=NO_WINDOW)
        self.out = r.stdout.decode("utf-8", "replace") + r.stderr.decode("utf-8", "replace")
        return r.returncode

    def head(self):
        return git(self.engine, "rev-parse", "HEAD")

    def exe(self):
        return read(os.path.join(self.engine, EXE)).strip()

    def result(self):
        state, message, log = read(os.path.join(self.engine, "build", "update", "result.txt")).splitlines()[:3]
        assert os.path.isfile(log), log
        return state, message, read(log)

    def relaunched(self):
        path = os.path.join(self.engine, "build", "relaunch.py.json")
        for _ in range(100):
            if os.path.isfile(path) and os.path.getsize(path):
                return json.loads(read(path))
            time.sleep(0.1)
        return None

    def assert_untouched(self, reason):
        state, message, _ = self.result()
        assert state == "failed" and reason in message, (state, message)
        assert self.head() == self.old and self.exe() == "exe v1 original", (self.head(), self.exe())
        apps = os.path.dirname(os.path.join(self.engine, EXE))
        assert os.listdir(apps) == ["yunreal_editor.exe"], os.listdir(apps)
        assert not os.path.exists(os.path.join(self.engine, "build", "update", "backup"))
        assert "--update-result" in (self.relaunched() or []), self.out


def case_success(s):
    s.publish("v2 새 기능")
    project = os.path.join(os.path.dirname(s.engine), "내 게임")
    os.makedirs(project)
    editor = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(3)"], creationflags=NO_WINDOW)
    t0 = time.monotonic()
    assert s.update("-EditorPid", str(editor.pid), "-Project", project, "-Scene", os.path.join(project, "a b.json")) == 0, s.out
    assert editor.poll() is not None and time.monotonic() - t0 > 2, "did not wait for the editor"
    state, message, log = s.result()
    assert state == "ok" and "실패" not in message, message
    assert s.exe().startswith("exe v2") and s.head() == git(s.origin, "rev-parse", "main"), s.exe()
    assert "sync-project --project" in open(os.path.join(s.engine, "build", "sync.txt"), "rb").read().decode("utf-8"), log
    args = s.relaunched()
    assert args and args[args.index("--scene") + 1].endswith("a b.json") and "--headless" in args, args
    assert project in args and not os.path.exists(os.path.join(s.engine, "build", "update", "backup")), args


def case_dirty(s):
    s.publish("v2")
    write(os.path.join(s.engine, "engine.txt"), "local edit\n")
    assert s.update() == 1, s.out
    s.assert_untouched("커밋하지 않은 변경")
    assert read(os.path.join(s.engine, "engine.txt")) == "local edit\n"


def case_branch(s):
    s.publish("v2")
    git(s.engine, "checkout", "-q", "-b", "topic")
    assert s.update() == 1, s.out
    s.assert_untouched("main 브랜치가 아닙니다")


def case_offline(s):
    s.publish("v2")
    git(s.engine, "remote", "set-url", "origin", os.path.join(os.path.dirname(s.engine), "gone.git"))
    assert s.update() == 1, s.out
    s.assert_untouched("받지 못했습니다")


def case_diverged(s):
    s.publish("v2")
    write(os.path.join(s.engine, "local.txt"), "x")
    git(s.engine, "add", "-A")
    git(s.engine, "commit", "-q", "-m", "local")
    s.old = s.head()
    assert s.update() == 1, s.out
    s.assert_untouched("받지 못했습니다")


def case_build_failure(s):
    s.publish("v2 BROKEN")
    before = os.stat(os.path.join(s.engine, EXE)).st_mtime_ns
    assert s.update() == 1, s.out
    s.assert_untouched("빌드에 실패")
    assert os.stat(os.path.join(s.engine, EXE)).st_mtime_ns == before
    assert "error C2143" in s.result()[2] and git(s.engine, "status", "--porcelain") == ""
    s.publish("v3")  # the next good commit still updates
    assert s.update() == 0 and s.exe() == "exe v3", s.out


def case_editor_stays_open(s):
    s.publish("v2")
    editor = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"], creationflags=NO_WINDOW)
    try:
        assert s.update("-EditorPid", str(editor.pid), "-ExitTimeoutSec", "1") == 1, s.out
    finally:
        editor.kill()
    assert s.result()[0] == "failed" and s.head() == s.old and s.exe() == "exe v1 original"
    assert not os.path.exists(os.path.join(s.engine, "build", "relaunch.py.json")), "relaunched a second editor"


def case_engine_program_running(s):
    s.publish("v2")
    busy = os.path.join(s.engine, "build", "windows-msvc-release", "yunreal_player.exe")
    shutil.copy(os.path.join(os.environ["SystemRoot"], "System32", "ping.exe"), busy)
    p = subprocess.Popen([busy, "-n", "60", "127.0.0.1"], stdout=subprocess.DEVNULL, creationflags=NO_WINDOW)
    try:
        assert s.update() == 1, s.out
    finally:
        p.kill()
    s.assert_untouched("실행 중")


def run_case(fn, template):
    t0 = time.monotonic()
    with tempfile.TemporaryDirectory(prefix="yr_update_", ignore_cleanup_errors=True) as tmp:
        try:
            fn(Sandbox(os.path.realpath(tmp), template))
        except Exception as e:  # noqa: BLE001 - report every case
            return fn.__name__, f"line {traceback.extract_tb(e.__traceback__)[1].lineno} {type(e).__name__}: {e}", time.monotonic() - t0
    return fn.__name__, None, time.monotonic() - t0


def main():
    if os.name != "nt" or not shutil.which("git"):
        print("skipped: needs Windows and git")
        return 77
    cases = [f for n, f in globals().items() if n.startswith("case_")]
    with tempfile.TemporaryDirectory(prefix="yr_update_t_", ignore_cleanup_errors=True) as template:
        Sandbox(os.path.realpath(template))
        with concurrent.futures.ThreadPoolExecutor(len(cases)) as pool:  # each case has its own folder
            results = list(pool.map(lambda f: run_case(f, template), cases))
    for name, err, sec in results:
        print(f"{'FAIL' if err else 'ok  '} {name} ({sec:.1f} s){': ' + err if err else ''}")
    return 1 if any(err for _, err, _ in results) else 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main())
