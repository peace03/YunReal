#!/usr/bin/env python3
"""Phase I-3 captures, the same steps for the build before and after the change.

  frontend  seven RmlUi screens at 1280x720 over MCP, and at 1920x1080 as the real player draws them
            (virtual gamepad script, `shot` command)
  overlay   the player window with --edit-overlay --hot-reload, two broken material files, 720p / 1080p
  editor    yunreal_editor --headless, 720p / 1080p
  off       3D frame with the UI off (SHA-256, for the 0 px comparison)
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(REPO / "docs/experiments/phase_g1b"))
from verify_g1b import McpClient  # noqa: E402

ARENA = "samples/03_vertical_slice/scenes/arena.yun.scene.json"
SKYLINE = "samples/skyline42/skyline42_d1d.yun.scene.json"
LOCALES = ["ko", "en", "ja", "de"]
SIZES = [(1280, 720), (1920, 1080)]


def screens(c: McpClient, cap, locale: str) -> None:
    """Walks all seven screens by action id; cap(name) is called on each. Fails on a wrong screen or language."""
    def act(action: str, expect: str) -> None:
        c.call("flow.action", {"action": action})
        st = c.call("flow.update", {"dt": 0.3})  # also ends the focus colour transition
        assert st["active_screen"] == expect, (action, expect, st["active_screen"])

    act("title.settings", "settings")
    for _ in range(LOCALES.index(locale)):  # the settings row cycles ko -> en -> ja -> de
        act("settings.cycle_locale", "settings")
    act("settings.apply", "title")
    st = c.call("flow.status", {})
    assert st["locale"] == locale, (locale, st["locale"])

    cap("title")
    act("title.save_load", "saveload")
    act("saveload.save", "saveload")
    cap("saveload")
    act("saveload.load", "loading")
    cap("loading")
    for _ in range(4):
        st = c.call("flow.update", {"dt": 0.25})
    assert st["active_screen"] == "gameplay", st
    cap("play")
    act("__pause", "pause")
    cap("pause")
    act("pause.settings", "settings")
    cap("settings")
    act("settings.cancel", "pause")
    act("pause.ending", "ending")
    cap("ending")


def frontend_mcp(player: Path, out: Path, tag: str, size: tuple[int, int], locales: list[str]) -> dict:
    result: dict = {"validation_errors": 0, "overflow": {}}
    for loc in locales:
        c = McpClient(player, REPO, ARENA)
        try:
            c.call("flow.status", {"enable": True, "initial_screen": "title", "width": size[0], "height": size[1]})

            def cap(name: str) -> None:
                p = out / f"i3_{tag}_{name}_{loc}_{size[1]}p.png"
                r = c.call("ui.capture_screen", {"path": str(p), "width": size[0], "height": size[1]})
                result["validation_errors"] = max(result["validation_errors"], int(r.get("validation_errors", 0)))
                if loc == locales[0]:
                    doc = "gameplay" if name == "play" else name
                    result["overflow"][name] = c.call("ui.audit_overflow", {"document": doc, "locales": LOCALES})

            screens(c, cap, loc)
        finally:
            c.close()
    return result


PAD = """screen title
wait 1.5
shot {o}/title_ko.png
tap dpdown
tap a
screen saveload
wait 0.3
shot {o}/saveload_ko.png
tap b
screen title
tap a


screen gameplay 90
wait 1.5
shot {o}/play_ko.png
tap start
screen pause
shot {o}/pause_ko.png
tap dpdown
tap dpdown
tap a
screen settings
wait 0.3
shot {o}/settings_ko.png
quit
"""


def frontend_player(player: Path, out: Path, tag: str, tmp: Path) -> dict:
    """1080p exactly as the player scales it."""
    shots = tmp / f"pad_{tag}"
    shutil.rmtree(shots, ignore_errors=True)
    shots.mkdir(parents=True)
    script = tmp / f"i3_{tag}.pad.txt"
    script.write_text(PAD.format(o=shots.as_posix()), encoding="utf-8")
    r = subprocess.run([str(player), "--scene", SKYLINE, "--play", "samples/skyline42/scripts/play.luau",
                        "--frontend-ui", "--bg-input", "--virtual-pad", str(script)],
                       cwd=REPO, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=400)
    log = r.stdout + r.stderr
    (tmp / f"player_{tag}.log").write_text(log, encoding="utf-8")
    names = []
    for p in sorted(shots.glob("*.png")):
        shutil.move(p, out / f"i3_{tag}_player_{p.stem}_1080p.png")
        names.append(p.stem)
    return {"exit": r.returncode, "shots": names, "validation_lines": len(re.findall(r"VUID", log))}


def grab_window(pid: int, path: Path) -> tuple[int, int]:
    """Client area of the process's window, also when it is behind others."""
    from PIL import Image

    u, g = ctypes.windll.user32, ctypes.windll.gdi32
    u.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    for f in (u.GetDC, g.CreateCompatibleDC, g.CreateCompatibleBitmap, g.SelectObject):
        f.restype = ctypes.c_void_p
    found: list[int] = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
    def each(hwnd, _):
        owner = ctypes.c_ulong()
        u.GetWindowThreadProcessId(ctypes.c_void_p(hwnd), ctypes.byref(owner))
        if owner.value == pid and u.IsWindowVisible(ctypes.c_void_p(hwnd)):
            found.append(hwnd)
        return True

    u.EnumWindows(each, None)
    hwnd = ctypes.c_void_p(found[0])
    rect = (ctypes.c_long * 4)()
    u.GetClientRect(hwnd, rect)
    w, h = rect[2], rect[3]
    screen = ctypes.c_void_p(u.GetDC(None))
    dc = ctypes.c_void_p(g.CreateCompatibleDC(screen))
    bmp = ctypes.c_void_p(g.CreateCompatibleBitmap(screen, w, h))
    g.SelectObject(dc, bmp)
    u.PrintWindow(hwnd, dc, 3)  # client only | full content
    head = (ctypes.c_uint32 * 10)(40, w, (-h) & 0xFFFFFFFF, 1 | (32 << 16), 0, 0, 0, 0, 0, 0)
    buf = ctypes.create_string_buffer(w * h * 4)
    g.GetDIBits(dc, bmp, 0, h, buf, head, 0)
    Image.frombuffer("RGB", (w, h), buf, "raw", "BGRX", 0, 1).save(path)
    g.DeleteObject(bmp)
    g.DeleteDC(dc)
    u.ReleaseDC(None, screen)
    return w, h


def make_demo(tmp: Path, name: str) -> tuple[Path, list[Path]]:
    """A copy of the arena with a few Korean entity names, so the checked-in files stay untouched."""
    demo = tmp / f"demo_{name}"
    shutil.rmtree(demo, ignore_errors=True)
    shutil.copytree(REPO / "samples/03_vertical_slice", demo)
    scene = demo / "scenes/arena.yun.scene.json"
    text = scene.read_text(encoding="utf-8")
    text = text.replace("samples/03_vertical_slice/", demo.relative_to(REPO).as_posix() + "/")
    for a, b in (("hero_drone", "정찰_드론"), ("wall_north", "북쪽_벽"), ("orb_alpha", "구슬_알파")):
        text = text.replace(f'"{a}"', f'"{b}"')
    scene.write_text(text, encoding="utf-8")
    return scene, sorted((demo / "materials").glob("*.yun.mat.json"))[:2]


def overlay(player: Path, out: Path, tag: str, tmp: Path) -> dict:
    result = {}
    for w, h in SIZES:
        scene, materials = make_demo(tmp, f"overlay_{tag}")
        log = (tmp / f"overlay_{tag}_{h}.log").open("w", encoding="utf-8")
        p = subprocess.Popen([str(player), "--scene", str(scene), "--edit-overlay", "--hot-reload", "100", "--width", str(w),
                              "--height", str(h)], cwd=REPO, stdout=log, stderr=subprocess.STDOUT)
        try:
            log_path = tmp / f"overlay_{tag}_{h}.log"
            deadline = time.time() + 120
            while "Scene prewarm" not in log_path.read_text(encoding="utf-8", errors="replace"):
                assert time.time() < deadline and p.poll() is None, "the player did not start"
                time.sleep(0.5)
            time.sleep(4)
            for m in materials:
                m.write_text(m.read_text(encoding="utf-8").replace('"roughness": 0', '"roughness": 거칠기'),
                             encoding="utf-8")
            time.sleep(5)
            result[f"{h}p"] = grab_window(p.pid, out / f"i3_{tag}_overlay_{h}p.png")
        finally:
            p.terminate()
            p.wait(30)
            log.close()
        text = (tmp / f"overlay_{tag}_{h}.log").read_text(encoding="utf-8", errors="replace")
        result[f"{h}p_vuid"] = len(re.findall("VUID", text))
    return result


def editor(exe: Path, out: Path, tag: str, tmp: Path) -> dict:
    result = {}
    scene, _ = make_demo(tmp, f"editor_{tag}")
    for w, h in SIZES:
        shot = tmp / f"editor_{tag}_{h}"
        r = subprocess.run([str(exe), "--headless", "--scene", str(scene), "--frames", "8", "--width", str(w),
                            "--height", str(h), "--out", str(shot)],
                           cwd=REPO, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300)
        shutil.copy(shot / "editor_frame.png", out / f"i3_{tag}_editor_{h}p.png")
        result[f"{h}p"] = {"exit": r.returncode, "vuid": len(re.findall("VUID", r.stdout + r.stderr)),
                           "tail": (r.stdout + r.stderr)[-300:] if r.returncode else ""}
    return result


def off(player: Path, tmp: Path) -> dict:
    result = {}
    for name, scene in (("arena", ARENA), ("skyline42", SKYLINE)):
        for w, h in SIZES:
            c = McpClient(player, REPO, scene)
            try:
                d = tmp / "off"
                shutil.rmtree(d, ignore_errors=True)
                d.mkdir(parents=True)
                files = c.call("render.capture_aov", {"aovs": ["lit"], "width": w, "height": h, "output_dir": str(d)})
                files = files if isinstance(files, list) else files["files"]
                result[f"{name}_{h}p"] = hashlib.sha256(Path(files[0]).read_bytes()).hexdigest()
            finally:
                c.close()
    return result


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--player", type=Path, required=True)
    ap.add_argument("--editor", type=Path, required=True)
    ap.add_argument("--tag", required=True)
    ap.add_argument("--only", nargs="*", default=["frontend", "player", "overlay", "editor", "off"])
    ap.add_argument("--locales", nargs="*", default=LOCALES)
    ap.add_argument("--out", type=Path, default=Path(os.environ["LOCALAPPDATA"]) / "YunReal/phase_i_shots")
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    tmp = REPO / "build/i3_tmp"
    tmp.mkdir(parents=True, exist_ok=True)
    result: dict = {}
    if "off" in a.only:
        result["off"] = off(a.player, tmp)
    if "frontend" in a.only:
        for size in SIZES:
            # The build before this phase draws MCP captures without the player's 1080p scale.
            if a.tag == "before" and size[1] != 720:
                continue
            result[f"frontend_{size[1]}p"] = frontend_mcp(a.player, a.out, a.tag, size, a.locales)
    if "player" in a.only:
        result["frontend_player_1080p"] = frontend_player(a.player, a.out, a.tag, tmp)
    if "overlay" in a.only:
        result["overlay"] = overlay(a.player, a.out, a.tag, tmp)
    if "editor" in a.only:
        result["editor"] = editor(a.editor, a.out, a.tag, tmp)
    path = tmp / f"captures_{a.tag}_{'_'.join(a.only)}.json"
    path.write_text(json.dumps(result, indent=1, ensure_ascii=False), encoding="utf-8")
    slim = {k: ({**v, "overflow": {n: o["total_overflows"] for n, o in v["overflow"].items()}}
                if isinstance(v, dict) and "overflow" in v else v) for k, v in result.items()}
    print(json.dumps(slim, indent=1, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
