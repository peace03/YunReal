"""Portfolio figures (needs numpy + matplotlib). usage: g3c_shots.py <wav dir> <aligned base> <results dir> <shots dir>"""
import json
import os
import sys
import wave

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

wav_dir, aligned, res, out = sys.argv[1:5]
plt.rcParams.update({"font.family": "Malgun Gothic", "axes.unicode_minus": False})


def read(path):
    with wave.open(path) as w:
        return np.frombuffer(w.readframes(w.getnframes()), "<i2") / 32768, w.getframerate()


def save(name):
    plt.tight_layout()
    plt.savefig(os.path.join(out, name), dpi=110, pil_kwargs={"quality": 88})
    plt.close()


# 1. waveform + syllable timestamps + lipsync channels
x, sr = read(aligned + ".wav")
al = json.load(open(aligned + ".align.json", encoding="utf-8"))
clip = json.load(open(aligned + ".yfacial.json", encoding="utf-8"))
fig, (a, b) = plt.subplots(2, 1, figsize=(12, 5.5), sharex=True)
a.plot(np.arange(len(x)) / sr, x, lw=.4, color="#345")
for w in al["words"]:
    for s in w["syllables"]:
        a.axvspan(s["start"], s["end"], alpha=.12, color="#e80")
        a.axvline(s["start"], color="#e80", lw=.6)
        a.text((s["start"] + s["end"]) / 2, .82, s["syllable"], ha="center", fontsize=11)
a.set_ylim(-1, 1)
a.set_title("강제 정렬: 음절 시각 (CosyVoice3 합성 → kresnik CTC)")
for ch in ("jawOpen", "mouthClose", "mouthPucker", "mouthStretchLeft"):
    tr = next((t for t in clip["tracks"] if t["channel"] == ch), None)
    if tr:
        b.plot([k[0] for k in tr["keys"]], [k[1] for k in tr["keys"]], label=ch, lw=1.2)
b.legend(ncol=4, fontsize=8)
b.set_title("립싱크 클립 (.yfacial.json, ARKit)")
b.set_xlabel("초")
save("g3c_align_lipsync.jpg")

# 2. spectrograms: neutral vs instructed
fig, axes = plt.subplots(2, 3, figsize=(12, 6), sharey=True)
items = [("중립", "cosyvoice3_neutral_f_l1"), ("angry (en)", "cosyvoice3_emotion_angry-en_l1"),
         ("sad (en)", "cosyvoice3_emotion_sad-en_l1"), ("whisper (en)", "cosyvoice3_emotion_whisper-en_l1"),
         ("happy (zh)", "cosyvoice3_emotion_happy-zh_l1"), ("한국어 지시 → 지시문을 읽음", "cosyvoice3_emotion_happy-ko_l1")]
for ax, (title, ident) in zip(axes.flat, items):
    path = f"{wav_dir}/g3c_{ident}.wav"
    if not os.path.exists(path):  # Korean instructions are refused now; show the run that found the leak
        path = f"{wav_dir}/g3c_before_fix/g3c_{ident}.wav"
    x, sr = read(path)
    ax.specgram(x, NFFT=1024, Fs=sr, noverlap=768, cmap="magma", vmin=-120)
    ax.set_ylim(0, 6000)
    ax.set_title(f"{title} · {len(x) / sr:.1f} s", fontsize=10)
fig.suptitle("CosyVoice3: 같은 문장, 감정 지시별 스펙트로그램")
save("g3c_emotion_spectrograms.jpg")

# 3. instruction leakage by model and instruction language
rows = json.load(open(os.path.join(res, "asr_eval.json"), encoding="utf-8"))
old = json.load(open(os.path.join(res, "asr_eval_before_fix.json"), encoding="utf-8"))
rows += [r for r in old if r["model"] == "cosyvoice3" and r["kind"] == "emotion" and r["id"].split("_")[2].endswith("-ko")]
models = ["cosyvoice3", "qwen3-design", "qwen3-custom"]
plt.figure(figsize=(9, 4.5))
for i, lang in enumerate(("ko", "en", "zh")):
    vals, labels = [], []
    for m in models:
        sel = [r for r in rows if r["model"].startswith(m) and r["kind"].startswith("emotion")
               and r["id"].split("_")[2].endswith("-" + lang)]
        vals.append(100 * sum(r["leak"] for r in sel) / len(sel))
        labels.append(f"{sum(r['leak'] for r in sel)}/{len(sel)}")
    bars = plt.bar(np.arange(3) + (i - 1) * .27, vals, .25, label=f"지시 언어 {lang}")
    plt.bar_label(bars, labels, fontsize=9)
plt.xticks(range(3), ["CosyVoice3", "Qwen3 VoiceDesign 1.7B", "Qwen3 CustomVoice 0.6B\n(지시 무시)"])
plt.ylabel("지시문 누출 (%)")
plt.ylim(0, 100)
plt.legend()
plt.title("감정 지시문이 음성으로 새어 나온 비율 (Whisper 받아쓰기)")
save("g3c_instruction_leakage.jpg")

# 4. did the instruction change the delivery
pro = [r for r in json.load(open(os.path.join(res, "prosody.json"), encoding="utf-8")) if r["model"] == "cosyvoice3"]
emos = ["neutral", "angry", "happy", "sad", "fear", "whisper"]
fig, (a, b) = plt.subplots(1, 2, figsize=(11, 4))
for ax, key, title in ((a, "f0_hz", "기본 주파수 F0 중앙값 (Hz)"), (b, "dur_s", "발화 길이 (s)")):
    for i, lang in enumerate(("en", "zh")):
        v = [next(r[key] for r in pro if r["emotion"] == e and r["lang"] in (lang, "-")) for e in emos]
        ax.bar(np.arange(6) + (i - .5) * .38, v, .36, label=lang)
    ax.set_xticks(range(6), emos, fontsize=9)
    ax.set_title(title)
    ax.legend()
save("g3c_emotion_prosody.jpg")
