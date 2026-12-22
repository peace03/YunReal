import glob, json, os, sys, wave
import numpy as np, matplotlib; matplotlib.use("Agg")
import matplotlib.pyplot as plt
from scipy import signal
sys.path.insert(0, sys.argv[1]); import bgm_gen as B
OUT = os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_f3_shots", "bgm_hq_ab")

def read(p):
    with wave.open(p, "rb") as w:
        sr = w.getframerate(); x = np.frombuffer(w.readframes(w.getnframes()), "<i2").reshape(-1, 2) / 32767.0
    return x, sr

def edge(part, x, sr):
    w = sr // 10
    med = np.median([np.sqrt((x[j:j + w] ** 2).mean()) for j in range(0, len(x) - w, w)])
    return float(20 * np.log10(np.sqrt((part ** 2).mean()) / med + 1e-9))

def chroma(x, sr):
    f, t, Z = signal.stft(x.mean(1), sr, nperseg=8192, noverlap=4096)
    m = (f > 60) & (f < 2000); pc = np.round(12 * np.log2(f[m] / 440)).astype(int) % 12
    C = np.stack([(np.abs(Z[m][pc == k]) ** 2).sum(0) for k in range(12)])
    C = np.sqrt(C); C /= np.linalg.norm(C, axis=0) + 1e-9
    C -= C.mean(1, keepdims=True)
    return C

def chroma_sim(a, b):
    n = min(a.shape[1], b.shape[1]); a, b = a[:, :n].ravel(), b[:, :n].ravel()
    return float(a @ b / (np.linalg.norm(a) * np.linalg.norm(b)))

def metrics(p):
    x, sr = read(p); l, r = x[:, 0], x[:, 1]
    f, P = signal.welch(x, sr, nperseg=8192, axis=0); P = P.sum(1); tot = P[(f >= 20)].sum()
    def band(lo, hi): return 10 * np.log10(P[(f >= lo) & (f < hi)].sum() / tot + 1e-20)
    tp = 20 * np.log10(np.abs(signal.resample_poly(x, 4, 1, axis=0)).max())
    k = np.array([B._k_weight(l.tolist(), sr), B._k_weight(r.tolist(), sr)])
    win = 3 * sr; st = np.array([-0.691 + 10 * np.log10((k[:, i:i + win] ** 2).mean(1).sum() + 1e-20) for i in range(0, k.shape[1] - win, sr // 10)])
    st = st[st > -70]; st = st[st > st.mean() - 20]
    lufs = B.loudness_lufs(l.tolist(), r.tolist(), sr)
    cum = np.cumsum(P) / P.sum()
    return dict(lufs=lufs, true_peak=tp, plr=tp - lufs, crest=20 * np.log10(np.abs(x).max() / np.sqrt((x ** 2).mean())),
                st_range=float(np.percentile(st, 95) - np.percentile(st, 10)),
                sub_250=band(20, 250), mid=band(250, 2000), presence=band(2000, 8000), air_8_20k=band(8000, 20000),
                rolloff99=float(f[np.searchsorted(cum, 0.99)]), lr_corr=float(np.corrcoef(l, r)[0, 1]),
                head_db=edge(x[:sr // 2], x, sr), tail_db=edge(x[-sr // 2:], x, sr), lr_balance_db=float(10 * np.log10((r ** 2).mean() / (l ** 2).mean())), seconds=len(x) / sr)

res = {}
for song in ("forest_calm", "battle_drive"):
    files = {os.path.basename(p)[len(song) + 1:-4]: p for d in ("", "extra") for p in glob.glob(os.path.join(OUT, d, song + "_*.wav"))}
    base = chroma(*read(files["turbo_existing"]))
    for n, p in sorted(files.items()):
        res[f"{song}/{n}"] = dict(metrics(p), chroma_vs_turbo=chroma_sim(base, chroma(*read(p))))

    main = [("turbo_existing", "Turbo (existing)"), ("hq_raw", "HQ raw (XL SFT, new prompt)"), ("hq_master", "HQ + mastering")]
    fig, ax = plt.subplots(3, 2, figsize=(16, 11), gridspec_kw=dict(width_ratios=[3, 1]))
    for i, (n, title) in enumerate(main):
        x, sr = read(files[n]); m = res[f"{song}/{n}"]
        f, t, Z = signal.stft(x.mean(1), sr, nperseg=2048, noverlap=1536)
        im = ax[i, 0].pcolormesh(t, f / 1000, 20 * np.log10(np.abs(Z) + 1e-7), vmin=-110, vmax=-20, cmap="magma", shading="auto", rasterized=True)
        ax[i, 0].axhline(8, color="cyan", lw=.8, ls="--"); ax[i, 0].set_ylim(0, 22); ax[i, 0].set_ylabel("kHz")
        ax[i, 0].set_title(f"{song} - {title}:  {m['lufs']:.1f} LUFS, TP {m['true_peak']:.1f} dBTP, 3s range {m['st_range']:.1f} LU, 8-20k {m['air_8_20k']:.1f} dB", fontsize=10)
        w = sr // 10; env = [20 * np.log10(np.sqrt((x[j:j + w] ** 2).mean()) + 1e-6) for j in range(0, len(x) - w, w)]
        ax[i, 1].plot(np.arange(len(env)) / 10, env, lw=.8); ax[i, 1].set_ylim(-50, 0); ax[i, 1].set_title("100 ms RMS (dBFS)", fontsize=9)
    ax[2, 0].set_xlabel("s")
    fig.tight_layout(); fig.colorbar(im, ax=ax[:, 0], shrink=.5, label="dB", pad=.01)
    fig.savefig(os.path.join(OUT, song + "_spectrogram.png"), dpi=110); plt.close(fig)

    groups = [("Model / prompt / mastering", ["turbo_existing", "turbo_newprompt", "xlsft_oldprompt", "hq_raw", "hq_master"]),
              ("Other candidates (new prompt)", ["turbo_newprompt", "sft2b_newprompt", "hq_raw", "xlsft_lm4b_newprompt", "xlsft_keepmelody"])]
    keys = ["sub_250", "mid", "presence", "air_8_20k"]
    fig, ax = plt.subplots(2, 3, figsize=(18, 9), gridspec_kw=dict(width_ratios=[3, 1.6, 1.6]))
    for row, (title, names) in enumerate(groups):
        for n in names:
            x, sr = read(files[n]); f, P = signal.welch(x.mean(1), sr, nperseg=8192)
            ax[row, 0].semilogx(f[1:], 10 * np.log10(P[1:] + 1e-14), lw=.9, label=n)
        ax[row, 0].axvspan(8000, 20000, alpha=.1); ax[row, 0].set_xlim(20, 24000); ax[row, 0].set_ylim(-125, -20)
        ax[row, 0].legend(fontsize=8); ax[row, 0].set_title(f"{song}: {title} - long-term spectrum (dB/Hz), shaded 8-20 kHz", fontsize=10)
        for j, n in enumerate(names):
            ax[row, 1].bar(np.arange(4) + j * .16, [res[f"{song}/{n}"][k] for k in keys], .16)
            ax[row, 2].bar(np.arange(3) + j * .16, [res[f"{song}/{n}"][k] for k in ("st_range", "crest", "plr")], .16)
        ax[row, 1].set_xticks(np.arange(4) + .32, ["20-250", "250-2k", "2-8k", "8-20k"]); ax[row, 1].set_title("band energy share (dB)", fontsize=10)
        ax[row, 2].set_xticks(np.arange(3) + .32, ["3s range (LU)", "crest (dB)", "PLR (dB)"]); ax[row, 2].set_title("dynamics", fontsize=10)
    fig.tight_layout(); fig.savefig(os.path.join(OUT, song + "_bands_dynamics.png"), dpi=110); plt.close(fig)
json.dump({k: {a: round(float(b), 3) for a, b in v.items()} for k, v in res.items()}, open("metrics.json", "w"), indent=1)
for k, v in res.items():
    print(k.ljust(40), " ".join(f"{a[:6]}={b:.2f}" for a, b in v.items() if a != "seconds"))
