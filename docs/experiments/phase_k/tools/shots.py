"""Phase K comparison pictures over the engine MCP (headless release player).
   python shots.py lens|fade|comfort|charts|sheet [--out DIR]     charts reads the CSVs of `yr_camera_tests "[curves]"`"""
import argparse
import csv
import json
import math
import os
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "docs", "experiments", "phase_h_b", "tools"))
from hb import Mcp  # noqa: E402

D1D = os.path.join(REPO, "samples", "skyline42", "skyline42_d1d.yun.scene.json")
FONT = "C:/Windows/Fonts/malgun.ttf"
LENSES = [24, 50, 85, 135]


def player(a, name, w=1280, h=720):
    a.tmp = os.path.join(a.out, "log_" + name)
    os.makedirs(a.tmp, exist_ok=True)
    return Mcp(a, D1D, w, h, validation=True)


def patch(m, entity, component, **fields):
    n = next(i for i, e in enumerate(json.load(open(D1D, encoding="utf-8"))["entities"]) if e["id"] == entity)
    m.call("scene.patch", patch=[{"op": "test", "path": f"/entities/{n}/id", "value": entity}] +
           [{"op": "add", "path": f"/entities/{n}/components/{component}/{k}", "value": v} for k, v in fields.items()])


def grid(rows, out, w=640):
    """rows: [(title, [(path, label)...])]"""
    from PIL import Image, ImageDraw, ImageFont
    f, ft = ImageFont.truetype(FONT, 20), ImageFont.truetype(FONT, 24)
    cols = max(len(r[1]) for r in rows)
    s = Image.new("RGB", (cols * w, 20000), (20, 20, 20))
    d = ImageDraw.Draw(s)
    y = 0
    for title, cells in rows:
        d.text((16, y + 8), title, fill=(240, 240, 240), font=ft)
        y += 48
        cw = cols * w // len(cells)
        hh = 0
        for i, (p, label) in enumerate(cells):
            im = Image.open(p).convert("RGB")
            h = cw * im.height // im.width
            hh = max(hh, h)
            s.paste(im.resize((cw, h), Image.LANCZOS), (i * cw, y))
            if label:
                d.rectangle((i * cw, y, i * cw + 24 + d.textlength(label, f), y + 36), fill=(0, 0, 0))
                d.text((i * cw + 12, y + 4), label, fill=(255, 255, 255), font=f)
        y += hh
    s.crop((0, 0, cols * w, y)).save(out)


def lens(a):
    m = player(a, "lens")
    m.call("camera.director", entity="Camera", enabled=False)
    subject, yaw = (3.4, 1.55, -6.7), math.radians(a.yaw)
    rows = []
    for tag, title in (("same_spot", "같은 자리에서 렌즈만 교체"), ("same_size", "인물 크기를 맞춰 거리 이동 (배경 압축)")):
        cells = []
        for mm in LENSES:
            dist = a.dist if tag == "same_spot" else a.dist * mm / 135.0
            pos = [subject[0] + math.sin(yaw) * dist, subject[1] + 0.05, subject[2] + math.cos(yaw) * dist]
            patch(m, "Camera", "Transform", position=pos, rotation_euler_deg=[-0.5, a.yaw, 0])
            o = m.call("camera.optics", entity="Camera", focal_mm=mm, f_stop=2.0, focus_m=dist, focus_pull_s=0)
            m.step(10)
            p = os.path.join(a.out, f"lens_{tag}_{mm}mm.png")
            m.shot(p, "Camera", 32)
            cells.append((p, f"{mm} mm  세로 {o['vertical_fov_deg']:.1f}°  {dist:.1f} m"))
            print(tag, mm, {k: round(o[k], 3) for k in ("vertical_fov_deg", "horizontal_fov_deg", "sharp_near_m", "sharp_far_m", "hyperfocal_m")}, flush=True)
        rows.append((title + ", f/2", cells))
    grid(rows, os.path.join(a.out, "K1_lens_24_50_85_135.png"))
    m.close()


def fade(a):
    m = player(a, "fade")
    cells = []
    for arm in (2.6, 1.1, 0.8, 0.55):
        patch(m, "Camera", "CameraDirector", arm_length=arm, fade_start_m=1.2, fade_end_m=0.3)
        for _ in range(60):
            m.step(1)
        p = os.path.join(a.out, f"fade_arm_{arm}.png")
        m.shot(p, "", 32)
        r = m.call("camera.rig")
        cells.append((p, f"팔 길이 {arm} m  투명화 {r['fade'] * 100:.0f}%"))
        print(arm, r["faded_entity"], r["fade"], flush=True)
    grid([("벽 근접 디더링 투명화 (1.2 m부터 시작, 0.3 m에서 사라짐)", cells)], os.path.join(a.out, "K2_dithered_fade.png"))
    m.close()


def comfort(a):
    m = player(a, "comfort", 1920, 1080)
    m.call("flow.status", enable=True, initial_screen="title", locale="ko", width=1920, height=1080)
    cap = lambda n, w=1920, h=1080: m.call("ui.capture_screen", path=os.path.join(a.out, n + ".png"), width=w, height=h)
    m.call("flow.push", screen="pause")
    m.call("flow.push", screen="settings")
    cap("ui_settings_ko")
    m.call("flow.action", action="settings.camera")
    cap("ui_comfort_ko_default")
    for action, arg in (("camera.slide", "shake:=0.3"), ("camera.slide", "head_bob:=0"), ("camera.slide", "fov:+5"), ("camera.slide", "fov_kick:-5"),
                        ("camera.slide", "vignette:=0.6"), ("camera.toggle_horizon_lock", ""), ("camera.toggle_reticle", "")):
        m.call("flow.action", action=action, arg=arg)
    print(cap("ui_comfort_ko"))
    cap("ui_comfort_ko_720", 1280, 720)
    m.call("flow.action", action="flow.back")
    m.call("flow.action", action="settings.apply")
    print(m.call("camera.comfort"))
    m.call("ui.set_locale", locale="de")
    m.call("flow.push", screen="settings")
    m.call("flow.action", action="settings.camera")
    cap("ui_comfort_de_720", 1280, 720)
    print(m.call("ui.audit_overflow", document="camera_comfort", locales=["ko", "en", "ja", "de"])["passed"])
    g = lambda n: os.path.join(a.out, n + ".png")
    grid([("환경 설정 → 카메라·멀미 방지 (RmlUi)", [(g("ui_comfort_ko_default"), "기본값"), (g("ui_comfort_ko"), "바꾼 값")]),
          ("", [(g("ui_settings_ko"), "들어가는 곳"), (g("ui_comfort_de_720"), "독일어 1280×720")])], os.path.join(a.out, "K3_comfort_settings.png"), 960)
    m.close()


def charts(a):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib import font_manager
    font_manager.fontManager.addfont(FONT)
    plt.rcParams.update({"font.family": "Malgun Gothic", "axes.unicode_minus": False, "font.size": 11, "text.color": "#191919",
                         "axes.labelcolor": "#666666", "xtick.color": "#666666", "ytick.color": "#666666", "axes.edgecolor": "#cccccc",
                         "axes.spines.top": False, "axes.spines.right": False, "axes.grid": True, "grid.color": "#ececec", "axes.titlesize": 13,
                         "axes.titlelocation": "left", "lines.linewidth": 2})
    blue, orange, aqua = "#257de0", "#f47230", "#00b894"
    load = lambda n: {k: [float(r[k]) for r in rows] for rows in [list(csv.DictReader(open(os.path.join(a.csv, n))))] for k in rows[0]}
    s = load("shake.csv")
    fig, ax = plt.subplots(2, 1, figsize=(12, 7), sharex=True, constrained_layout=True)
    ax[0].plot(s["t"], s["trauma"], color=blue, label="trauma (선형 감쇠)")
    ax[0].plot(s["t"], s["cubed"], color=orange, label="진폭 = trauma³")
    ax[0].set(title="약한 충격(0.5)은 진폭 12.5%, 강한 충격(1.0)은 100%", ylabel="0~1")
    ax[0].legend(frameon=False, loc="upper left")
    for k, c, n in (("pitch", blue, "피치"), ("yaw", orange, "요"), ("roll", aqua, "롤")):
        ax[1].plot(s["t"], s[k], color=c, label=n, lw=1.5)
    ax[1].set(title="펄린 노이즈 회전: 끝나면 정확히 0", ylabel="도", xlabel="초")
    ax[1].legend(frameon=False, loc="upper left", ncols=3)
    fig.savefig(os.path.join(a.out, "K4_trauma.png"), dpi=130)

    runs = {hz: load(f"inertial_{hz}.csv") for hz in (30, 60, 120)}
    for r in runs.values():
        for k in ("yaw", "cross_yaw"):  # continuous angle: no jump at +-180
            for i in range(1, len(r[k])):
                r[k][i] -= 360.0 * round((r[k][i] - r[k][i - 1]) / 360.0)
    full = runs[120]
    keep = [i for i, t in enumerate(full["t"]) if 0.7 <= t <= 2.1]
    f = {k: [v[i] for i in keep] for k, v in full.items()}
    fig, ax = plt.subplots(2, 2, figsize=(14, 8), constrained_layout=True)
    speed = lambda r, k: [(r[k][i + 1] - r[k][i]) / (r["t"][i + 1] - r["t"][i]) for i in range(len(r["t"]) - 1)]
    for x, (k, c, name, unit) in enumerate((("x", "cross_x", "위치 x", "m"), ("yaw", "cross_yaw", "요", "도"))):
        ax[0][x].plot(f["t"], f[c], color=orange, label="기존 크로스페이드")
        ax[0][x].plot(f["t"], f[k], color=blue, label="이너셜라이제이션")
        ax[0][x].set(title=f"{name} (1.0초에 카메라 전환)", ylabel=unit)
        ax[1][x].plot(f["t"][:-1], speed(f, c), color=orange, label="기존 크로스페이드")
        ax[1][x].plot(f["t"][:-1], speed(f, k), color=blue, label="이너셜라이제이션")
        ax[1][x].set(title=f"{name} 속도: 전환 순간의 끊김", ylabel=unit + "/s", xlabel="초")
        for row in (0, 1):
            ax[row][x].set_xlim(0.7, 2.1)
            ax[row][x].axvline(1.0, color="#999999", lw=1, ls=":")
        ax[0][x].legend(frameon=False)
    fig.savefig(os.path.join(a.out, "K5_inertialization.png"), dpi=130)

    ref = {round(t, 6): x for t, x in zip(full["t"], full["x"])}
    for hz in (30, 60):
        e = [abs(x - ref[round(t, 6)]) for t, x in zip(runs[hz]["t"], runs[hz]["x"]) if round(t, 6) in ref]
        print(f"{hz} fps vs 120 fps: max |dx| {max(e) * 1000:.3f} mm over {len(e)} samples")
    i = min(range(len(f["t"])), key=lambda j: abs(f["t"][j] - 1.0))
    for k, c in (("x", "cross_x"), ("yaw", "cross_yaw")):
        for n, key in (("inertialized", k), ("cross-fade", c)):
            v = speed(f, key)
            print(k, n, "largest velocity step around the switch", round(max(abs(v[j + 1] - v[j]) for j in range(i - 3, i + 3)), 3))


def bench(a):
    """Cost of the rig and the lens on path D at 1080p, variants in turn. One process, no validation."""
    import statistics
    from hb import D12
    a.tmp = os.path.join(a.out, "log_bench")
    os.makedirs(a.tmp, exist_ok=True)
    m = Mcp(a, D12, 1920, 1080)
    cam = m.call("camera.rig")["entity"]
    m.call("render.profile_frame", frames=200, warmup_frames=200)
    variants = {"off": ({"enabled": False}, {"enabled": False}),
                "rig": ({"enabled": True, "move": "handheld", "vibration_deg": 0.1, "dutch_deg": 3}, {"enabled": False}),
                "rig + f/2 lens": ({"enabled": True, "move": "handheld", "vibration_deg": 0.1, "dutch_deg": 3}, {"focal_mm": 35, "f_stop": 2, "focus_m": 4, "shutter_angle_deg": 180})}
    res = {k: [] for k in variants}
    for _ in range(4):
        for k, (rig, optics) in variants.items():
            m.call("camera.optics", entity=cam, **optics)
            m.call("camera.rig", entity=cam, **rig)
            res[k].append(m.call("render.profile_frame", frames=120, warmup_frames=30))
    for k, r in res.items():
        print(k, {q: round(statistics.median(x[q] for x in r), 3) for q in ("p50_ms", "p99_ms")},
              "gpu", round(statistics.median(x["total_gpu_ms"] for x in r), 3))
    m.close()


def sheet(a):
    g = lambda n: os.path.join(a.out, n + ".png")
    grid([("Phase K: 카메라 디렉터 v2", [(g("K1_lens_24_50_85_135"), "")]), ("", [(g("K2_dithered_fade"), "")]), ("", [(g("K3_comfort_settings"), "")]),
          ("Trauma 셰이크 / 이너셜라이제이션 전환", [(g("K4_trauma"), ""), (g("K5_inertialization"), "")])], g("K0_contact_sheet"), 1200)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["lens", "fade", "comfort", "charts", "bench", "sheet"])
    ap.add_argument("--exe", default=os.path.join(REPO, "build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe"))
    ap.add_argument("--cwd", default=REPO)
    ap.add_argument("--out", default=os.path.expandvars(r"%LOCALAPPDATA%\YunReal\phase_k_shots"))
    ap.add_argument("--csv", default="")
    ap.add_argument("--yaw", type=float, default=33.0)
    ap.add_argument("--dist", type=float, default=4.5)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    globals()[a.what](a)
