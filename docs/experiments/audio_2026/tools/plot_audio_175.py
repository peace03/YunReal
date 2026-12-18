"""Item 175 portfolio graphs.

Inputs (produced by the hidden Catch2 cases in tests/unit/physics_audio/test_audio_bench.cpp):
  <data_dir>/acoustics_175.json   ("[data175]", YR_AUDIO_DATA_DIR)
  <data_dir>/*.wav                ("[data175]", procedural renders and the wall walk)
  <results_dir>/audio_bench_175_run*.json ("[bench175]", YR_AUDIO_BENCH_OUT, one file per run)
  <results_dir>/acoustics_175.json

Usage: python plot_audio_175.py <data_dir> <results_dir> <shots_dir>
"""

import json
import sys
import wave
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402

SERIES = ["#257de0", "#f47230", "#00b894"]
TEXT = "#191919"
TEXT2 = "#666666"
GRID = "#e6e6e6"

plt.rcParams.update(
    {
        "font.family": ["Malgun Gothic", "DejaVu Sans"],
        "axes.unicode_minus": False,
        "axes.edgecolor": "#bdbdbd",
        "axes.labelcolor": TEXT,
        "axes.titlecolor": TEXT,
        "axes.grid": True,
        "grid.color": GRID,
        "grid.linewidth": 0.8,
        "xtick.color": TEXT2,
        "ytick.color": TEXT2,
        "axes.spines.top": False,
        "axes.spines.right": False,
        "lines.linewidth": 2.0,
        "figure.dpi": 110,
        "savefig.facecolor": "white",
    }
)


def read_wav(path):
    with wave.open(str(path), "rb") as w:
        rate = w.getframerate()
        ch = w.getnchannels()
        data = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).astype(np.float32) / 32768.0
    return data.reshape(-1, ch), rate


def spectrogram(x, rate, n=1024, hop=256):
    win = np.hanning(n).astype(np.float32)
    frames = 1 + (len(x) - n) // hop
    idx = np.arange(n)[None, :] + hop * np.arange(frames)[:, None]
    spec = np.abs(np.fft.rfft(x[idx] * win, axis=1)) ** 2
    db = 10.0 * np.log10(spec + 1e-12)
    t = (np.arange(frames) * hop + n / 2) / rate
    f = np.fft.rfftfreq(n, 1.0 / rate)
    return t, f, db.T


def draw_spec(ax, path, title, vmax=None):
    pcm, rate = read_wav(path)
    mono = pcm.mean(axis=1)
    t, f, db = spectrogram(mono, rate)
    top = vmax if vmax is not None else db.max()
    keep = f <= 12000
    im = ax.pcolormesh(t, f[keep] / 1000.0, db[keep], shading="auto", cmap="Blues", vmin=top - 70, vmax=top)
    rms = 20 * np.log10(np.sqrt(np.mean(mono**2)) + 1e-9)
    ax.set_title(f"{title}  (RMS {rms:.1f} dBFS)", fontsize=9)
    ax.grid(False)
    return im, db.max()


def plot_procedural(data, shots):
    pairs = [
        ("wind_calm", "바람 strength 0.4, gust 0.3"),
        ("wind_gale", "바람 strength 2.6, gust 0.9"),
        ("rain_light", "비 intensity 0.15"),
        ("rain_heavy", "비 intensity 0.95, 웅덩이 0.8"),
        ("waves_calm", "파도 바람 3 m/s, 파고 0.4 m"),
        ("waves_storm", "파도 바람 22 m/s, 파고 4 m"),
        ("waterfall_low", "폭포 유속 1 m/s, 낙차 2 m"),
        ("waterfall_high", "폭포 유속 3 m/s, 낙차 40 m"),
        ("steps_grass", "발소리 hardness 0.2 (풀)"),
        ("steps_stone_wet", "발소리 hardness 0.9, 젖음 0.9 (젖은 돌)"),
        ("leaves", "나뭇잎 바스락 (strength 1.5)"),
    ]
    tops = [read_spec_top(data / f"{k}.wav") for k, _ in pairs]
    vmax = max(tops)
    fig, axes = plt.subplots(3, 4, figsize=(15, 8.4), sharey=True)
    for ax, (key, title) in zip(axes.flat, pairs):
        draw_spec(ax, data / f"{key}.wav", title, vmax)
    axes.flat[-1].axis("off")
    for ax in axes[:, 0]:
        ax.set_ylabel("주파수 (kHz)")
    for ax in axes[-1, :3]:
        ax.set_xlabel("시간 (s)")
    fig.suptitle(
        "절차적 DSP 그래프: 같은 프리셋, 다른 ECS 구동값 (WAV 0개, 48 kHz 6 s, 스펙트로그램 공통 색 범위 70 dB)",
        fontsize=11,
        color=TEXT,
    )
    fig.tight_layout()
    fig.savefig(shots / "procedural_spectrograms.jpg", pil_kwargs={"quality": 85})
    plt.close(fig)


def read_spec_top(path):
    pcm, rate = read_wav(path)
    _, _, db = spectrogram(pcm.mean(axis=1), rate)
    return db.max()


def band_level(x, rate, lo, hi, n=2048, hop=1024):
    t, f, db = spectrogram(x, rate, n, hop)
    p = 10 ** (db / 10)
    sel = (f >= lo) & (f < hi)
    return t, 10 * np.log10(p[sel].sum(axis=0) + 1e-12)


def plot_walk(data, shots):
    off, rate = read_wav(data / "walk_acoustics_off.wav")
    on, _ = read_wav(data / "walk_acoustics_on.wav")
    fig = plt.figure(figsize=(13, 8))
    gs = fig.add_gridspec(3, 1, height_ratios=[1, 1, 1.1])
    top = max(read_spec_top(data / "walk_acoustics_off.wav"), read_spec_top(data / "walk_acoustics_on.wav"))
    a0 = fig.add_subplot(gs[0])
    draw_spec(a0, data / "walk_acoustics_off.wav", "음향 끔 (거리 감쇠 + HRTF)", top)
    a1 = fig.add_subplot(gs[1], sharex=a0)
    draw_spec(a1, data / "walk_acoustics_on.wav", "음향 켬 (회절 경로 + 투과 LPF + 기하 잔향 + 초기 반사 + HRTF)", top)
    for a in (a0, a1):
        a.set_ylabel("kHz")
    a2 = fig.add_subplot(gs[2], sharex=a0)
    for (sig, name, color) in ((off, "끔", SERIES[0]), (on, "켬", SERIES[1])):
        mono = sig.mean(axis=1)
        t, hi = band_level(mono, rate, 2000, 8000)
        _, lo = band_level(mono, rate, 50, 500)
        a2.plot(t, hi, color=color, label=f"{name}: 2–8 kHz")
        a2.plot(t, lo, color=color, linestyle="--", linewidth=1.5, label=f"{name}: 50–500 Hz")
    a2.set_ylabel("대역 에너지 (dB)")
    a2.set_xlabel("시간 (s): 청취자가 x = -10 → +10 m로 벽(폭 8 m, 높이 4 m, z = -4) 뒤를 지나감, 음원 = proc:waterfall")
    a2.legend(loc="lower center", ncol=4, frameon=False, fontsize=9)
    fig.suptitle("벽 뒤 걷기: 회절·차폐가 고역만 깎고 저역은 남긴다", fontsize=11)
    fig.tight_layout()
    fig.savefig(shots / "walk_acoustics_off_on.jpg", pil_kwargs={"quality": 85})
    plt.close(fig)


def plot_hrtf(acoustics, shots):
    rows = acoustics["hrtf"]
    az = np.array([r["az"] for r in rows])
    fig, (a, b) = plt.subplots(1, 2, figsize=(13, 4.4))
    a.plot(az, [r["ild_db"] for r in rows], color=SERIES[0], marker="o", markersize=4, label="광대역 ILD")
    a.plot(az, [r["ild_high_db"] for r in rows], color=SERIES[1], marker="o", markersize=4, label="4 kHz 이상 ILD")
    a.set_xlabel("방위각 (°, + = 오른쪽)")
    a.set_ylabel("오른쪽 − 왼쪽 레벨 (dB)")
    a.set_title("머리 그림자: 고역에서 최대 19 dB 차이")
    a.legend(frameon=False)
    itd_us = np.array([r["itd_samples"] for r in rows]) / 48000.0 * 1e6
    b.plot(az, itd_us, color=SERIES[0], marker="o", markersize=4)
    b.set_xlabel("방위각 (°, + = 오른쪽)")
    b.set_ylabel("ITD (µs, 교차상관 지연)")
    b.set_title("양이 시간차: ±625 µs (Woodworth 구형 머리 0.0875 m)")
    for ax in (a, b):
        ax.set_xticks(range(-180, 181, 45))
        ax.axhline(0, color="#9e9e9e", linewidth=0.8)
    fig.suptitle("구조적 HRTF (Brown-Duda 1998) 방위각 스윕 (3 m, 입력 = proc:waterfall 광대역 잡음)", fontsize=11)
    fig.tight_layout()
    fig.savefig(shots / "hrtf_ild_itd.png")
    plt.close(fig)


def plot_diffraction(acoustics, shots):
    rows = acoustics["diffraction"]
    x = np.array([r["x"] for r in rows])
    fig, (a, b) = plt.subplots(1, 2, figsize=(13, 4.2))
    a.plot(x, [r["gain_db"] for r in rows], color=SERIES[0])
    a.set_xlabel("청취자 x (m), 벽 x ∈ [-6, 6]")
    a.set_ylabel("회절 이득 (dB, 250 Hz Maekawa)")
    a.set_title("벽 가장자리에 가까울수록 덜 깎임")
    b.plot(x, [r["lowpass_hz"] for r in rows], color=SERIES[1])
    b.set_xlabel("청취자 x (m)")
    b.set_ylabel("저역 통과 차단 주파수 (Hz)")
    b.set_title("경로 차이가 커질수록 차단 주파수 하강")
    fig.suptitle(
        "가장자리 회절 경로 탐색: 음원 (0, 1.5, -8), 벽 z = -4 (12 m × 4 m), 청취자 z = 0을 따라 이동",
        fontsize=11,
    )
    fig.tight_layout()
    fig.savefig(shots / "diffraction_walk.png")
    plt.close(fig)


def plot_rt60(acoustics, shots):
    rows = acoustics["rt60"]
    fig, ax = plt.subplots(figsize=(6.4, 5.4))
    absorptions = sorted({r["absorption"] for r in rows})
    hi = max(max(r["rt60_est"], r["rt60_eyring"]) for r in rows) * 1.1
    ax.plot([0, hi], [0, hi], color="#9e9e9e", linewidth=1, linestyle="--", label="y = x")
    for color, alpha in zip(SERIES, absorptions):
        pts = [r for r in rows if r["absorption"] == alpha]
        ax.scatter(
            [r["rt60_eyring"] for r in pts],
            [r["rt60_est"] for r in pts],
            s=60,
            color=color,
            edgecolor="white",
            linewidth=2,
            label=f"흡음률 {alpha:.2f}",
            zorder=3,
        )
    worst = max(abs(r["rt60_est"] / r["rt60_eyring"] - 1) for r in rows) * 100
    ax.set_xlabel("Eyring 해석값 RT60 (s), 상자 방 실제 V·S")
    ax.set_ylabel("광선 추정 RT60 (s), 청취자 광선 256개")
    ax.set_title(f"방 부피 52~4800 m³, 최대 오차 {worst:.1f}%", fontsize=10)
    ax.legend(frameon=False)
    ax.set_xlim(0, hi)
    ax.set_ylim(0, hi)
    fig.suptitle("기하 기반 동적 잔향: 광선 거리 통계 → V, S → Eyring", fontsize=11)
    fig.tight_layout()
    fig.savefig(shots / "rt60_estimate.png")
    plt.close(fig)


def plot_bench(runs, shots):
    bench = runs[-1]
    rows = bench["main_thread"]
    fig, (a, b) = plt.subplots(1, 2, figsize=(14, 4.8))
    for color, mode, name in ((SERIES[0], "sync", "동기(기존)"), (SERIES[1], "async", "비동기 파이프라인")):
        pts = [r for r in rows if r["mode"] == mode]
        n = [r["sources"] for r in pts]
        a.plot(n, [r["update_ms"]["p99"] for r in pts], color=color, marker="o", markersize=6, label=f"{name} p99")
        a.plot(n, [r["update_ms"]["mean"] for r in pts], color=color, linestyle="--", linewidth=1.5, label=f"{name} 평균")
    a.axhline(0.1, color="#9e9e9e", linewidth=1)
    a.text(16, 0.104, "가드레일 0.1 ms", color=TEXT2, fontsize=9)
    a.set_xscale("log", base=2)
    a.set_xticks([16, 64, 128, 256])
    a.set_xticklabels(["16", "64", "128", "256"])
    a.set_xlabel("음원 수 (음향·HRTF 끔)")
    a.set_ylabel("메인 스레드 update (ms)")
    a.set_title("메인 스레드 비용")
    a.legend(frameon=False, fontsize=9)

    rt = bench["realtime"]
    labels = []
    for r in rt:
        feat = "음향+HRTF" if r["acoustics"] else "기본"
        labels.append(f"{r['sources']} {'비동기' if r['mode'] == 'async' else '동기'}\n{feat}")
    y = np.arange(len(rt))
    b.barh(y, [r["update_ms"]["mean"] for r in rt], height=0.6, color=SERIES[0])
    for i, (yi, r) in enumerate(zip(y, rt)):
        xr = "·".join(str(run["realtime"][i]["xruns"]) for run in runs)
        b.text(
            r["update_ms"]["mean"] + 0.02,
            yi,
            f"{r['update_ms']['mean']:.3f} ms · 오디오 블록 {r['block_ms']['mean']:.1f}/10 ms · xrun {xr} (/{r['blocks']}, {len(runs)}회)",
            va="center",
            fontsize=8.5,
            color=TEXT,
        )
    b.set_yticks(y)
    b.set_yticklabels(labels, fontsize=8.5)
    b.invert_yaxis()
    b.set_xlim(0, 2.9)
    b.set_xlabel("메인 스레드 update 평균 (ms), 실시간 6 s, 10 ms 블록 장치 모델")
    b.set_title("실시간: 음향을 켜면 비동기가 메인 스레드를 지킨다")
    b.grid(axis="y", visible=False)
    fig.suptitle("오디오 파이프라인 측정 (릴리스, 헤드리스 null 백엔드)", fontsize=11)
    fig.tight_layout()
    fig.savefig(shots / "pipeline_bench.png")
    plt.close(fig)


def main():
    data, results, shots = (Path(p) for p in sys.argv[1:4])
    shots.mkdir(parents=True, exist_ok=True)
    acoustics = json.loads((results / "acoustics_175.json").read_text(encoding="utf-8"))
    runs = [json.loads(p.read_text(encoding="utf-8")) for p in sorted(results.glob("audio_bench_175_run*.json"))]
    plot_procedural(data, shots)
    plot_walk(data, shots)
    plot_hrtf(acoustics, shots)
    plot_diffraction(acoustics, shots)
    plot_rt60(acoustics, shots)
    plot_bench(runs, shots)


if __name__ == "__main__":
    main()
