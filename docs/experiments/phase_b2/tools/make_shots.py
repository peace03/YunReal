# Item 180: charts for shots/ from results/ and the raw runs in out/ (PIL only, no matplotlib).
#   python -P docs/experiments/phase_b2/tools/make_shots.py
import csv
import json
import os

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
B2 = os.path.abspath(os.path.join(HERE, ".."))
OUT, RES, SHOTS = (os.path.join(B2, d) for d in ("out", "results", "shots"))
FONT = "C:/Windows/Fonts/malgun.ttf"
W, H, M = 1200, 620, 90
BG, FG, GRID = (250, 250, 248), (30, 30, 30), (220, 220, 215)
C_BEFORE, C_AFTER, C_ACC = (200, 90, 70), (60, 120, 190), (90, 160, 90)


def font(size):
    return ImageFont.truetype(FONT, size)


def canvas(title):
    img = Image.new("RGB", (W, H), BG)
    d = ImageDraw.Draw(img)
    d.text((M, 24), title, fill=FG, font=font(24))
    return img, d


def bars(path, title, labels, series, unit, legend):
    """series: list of value lists (one per legend entry), drawn side by side per label."""
    img, d = canvas(title)
    vmax = max(max(s) for s in series) * 1.15
    x0, y0, x1, y1 = M, 80, W - 40, H - 90
    for i in range(5):
        y = y1 - (y1 - y0) * i / 4
        d.line([(x0, y), (x1, y)], fill=GRID)
        d.text((10, y - 10), f"{vmax * i / 4:.0f}", fill=FG, font=font(14))
    d.text((10, 50), unit, fill=FG, font=font(14))
    group = (x1 - x0) / len(labels)
    bw = group * 0.7 / len(series)
    colors = [C_BEFORE, C_AFTER, C_ACC, (150, 110, 180)]
    for gi, lab in enumerate(labels):
        for si, s in enumerate(series):
            bx = x0 + gi * group + group * 0.15 + si * bw
            by = y1 - (y1 - y0) * s[gi] / vmax
            d.rectangle([bx, by, bx + bw - 4, y1], fill=colors[si])
            d.text((bx, by - 20), f"{s[gi]:.1f}" if s[gi] < 100 else f"{s[gi]:.0f}", fill=FG, font=font(14))
        d.text((x0 + gi * group + group * 0.1, y1 + 10), lab, fill=FG, font=font(15))
    for si, name in enumerate(legend):
        d.rectangle([x0 + si * 260, H - 40, x0 + si * 260 + 18, H - 22], fill=colors[si])
        d.text((x0 + si * 260 + 26, H - 44), name, fill=FG, font=font(16))
    img.save(path)
    print("wrote", os.path.basename(path))


def lines(path, title, series, ymax, unit, legend, xlabel):
    img, d = canvas(title)
    x0, y0, x1, y1 = M, 80, W - 40, H - 90
    n = max(len(s) for s in series)
    for i in range(5):
        y = y1 - (y1 - y0) * i / 4
        d.line([(x0, y), (x1, y)], fill=GRID)
        d.text((10, y - 10), f"{ymax * i / 4:.0f}", fill=FG, font=font(14))
    d.text((10, 50), unit, fill=FG, font=font(14))
    d.text((x1 - 200, y1 + 12), xlabel, fill=FG, font=font(14))
    colors = [C_BEFORE, C_AFTER, C_ACC]
    for si, s in enumerate(series):
        pts = [(x0 + (x1 - x0) * i / max(1, n - 1), y1 - (y1 - y0) * min(v, ymax) / ymax) for i, v in enumerate(s)]
        d.line(pts, fill=colors[si], width=2)
    for si, name in enumerate(legend):
        d.rectangle([x0 + si * 420, H - 40, x0 + si * 420 + 18, H - 22], fill=colors[si])
        d.text((x0 + si * 420 + 26, H - 44), name, fill=FG, font=font(16))
    img.save(path)
    print("wrote", os.path.basename(path))


def main():
    os.makedirs(SHOTS, exist_ok=True)
    pso = json.load(open(os.path.join(RES, "pso_cache_ab.json"), encoding="utf-8"))["median_of_3"]
    order = ["drv_off", "cold_off", "warm", "cold_app"]
    bars(os.path.join(SHOTS, "pso_cache_ab.png"),
         "경로 D D12: 파이프라인 생성 시간 (3회 중앙값, 86개)", order,
         [[pso[c]["pipeline_ms_total"] for c in order], [pso[c]["pipeline_max_single_ms"] for c in order],
          [pso[c]["pipeline_ms_first_frame"] for c in order]], "ms",
         ["합계", "최대 단건", "첫 프레임(36개)"])

    def frame_ms(name):
        with open(os.path.join(OUT, "win", name), encoding="utf-8") as f:
            return [float(r["frame_ms"]) for r in csv.DictReader(f)]
    pre, nopre = frame_ms("final_d12_prewarm.csv"), frame_ms("final_d12_noprewarm.csv")
    bars(os.path.join(SHOTS, "first_gameplay_frame.png"),
         "창 모드 경로 D D12: 첫 게임 프레임 시간", ["첫 프레임", "2번째", "3번째"],
         [nopre[:3], pre[:3]], "ms", ["--no-prewarm", "기본(로딩 화면 prewarm)"])
    lines(os.path.join(SHOTS, "frame_time_windowed.png"),
          "창 모드 경로 D D12 프레임 시간 (900프레임, 수직 동기, 40 ms에서 자름)", [nopre, pre], 40.0, "ms",
          [f"--no-prewarm (첫 프레임 {nopre[0]:.0f} ms)", f"기본 prewarm (첫 프레임 {pre[0]:.1f} ms)"], "프레임")

    ramp = json.load(open(os.path.join(OUT, "ramp_warm2.json"), encoding="utf-8"))["first_use"]["frame_ms"]
    lines(os.path.join(SHOTS, "gpu_clock_ramp_frames.png"),
          "scene.prewarm 직후 프레임 시간 600프레임 (예열 0, 헤드리스 1080p)", [ramp[1:]], 40.0, "ms",
          ["프레임 시간"], "프레임")
    with open(os.path.join(OUT, "ramp_smi.csv"), encoding="utf-8") as f:
        clocks = [float(r[1].split()[0]) for r in csv.reader(f) if len(r) > 1]
    lines(os.path.join(SHOTS, "gpu_clock_ramp_smi.png"),
          "같은 종류 실행의 GPU 그래픽 클럭 (nvidia-smi 0.3초 간격)", [clocks], 2000.0, "MHz",
          ["그래픽 클럭"], "시간")

    q = json.load(open(os.path.join(RES, "p50_quiet.json"), encoding="utf-8"))["cases"]
    names = list(q)
    short = [n.replace("pathd_", "").replace("ms1_", "").replace("_player", " P").replace("_review_cam", " R") for n in names]
    bars(os.path.join(SHOTS, "p50_quiet_1080p.png"), "1080p p50 (3회 중앙값, 600프레임 예열 뒤 300프레임) — 예산 15.0 ms",
         short, [[q[n]["median"]["base"]["p50_ms"] for n in names], [q[n]["median"]["new"]["p50_ms"] for n in names]],
         "ms", ["origin/main 7edee15", "항목 180"])

    heap = json.load(open(os.path.join(RES, "heap_allocs.json"), encoding="utf-8"))["zones"]
    zones = ["render_frame", "record_submit_graph", "gbuffer", "shadow_cascades", "collect_draws"]
    bars(os.path.join(SHOTS, "heap_allocs_per_frame.png"), "경로 D D12: 프레임당 힙 할당 수 (구역 포함 합)", zones,
         [[heap["probe3_d12"].get(z, 0) for z in zones], [heap["heap_after2_d12"].get(z, 0) for z in zones]],
         "allocs", ["origin/main", "항목 180"])


if __name__ == "__main__":
    main()
