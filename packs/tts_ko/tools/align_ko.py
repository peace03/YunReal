"""pack:tts-ko — forced alignment of Korean speech: subtitle and lipsync timestamps.

    python packs/tts_ko/tools/align_ko.py line.wav --text "문을 열어 주세요."

Writes next to the WAV: <name>.align.json (words and syllables), <name>.srt (subtitle cues) and
<name>.yfacial.json (ARKit clip for the engine's facial.play). Method: CTC forced alignment
(torchaudio.functional.forced_align) over a Hangul-syllable wav2vec2 model
(kresnik/wav2vec2-large-xlsr-korean, Apache-2.0). No tokenizer or G2P dependency.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import g2p_ko  # noqa: E402

HOP = 0.02  # wav2vec2 frame stride at 16 kHz


def silent_frames(x16k, frames, gap=0.15):
    """CTC frames inside a pause of at least `gap` seconds (shorter dips are stop closures)."""
    import numpy as np
    n = int(HOP * 16000)
    floor = float(np.abs(x16k).max()) * 10 ** (-35 / 20)
    quiet = [a * n + n > len(x16k) or np.sqrt(np.mean(x16k[a * n:a * n + n] ** 2)) <= floor for a in range(frames)]
    out, a = np.zeros(frames, bool), 0
    while a < frames:
        b = a
        while b < frames and quiet[b]:
            b += 1
        if (b - a) * HOP >= gap:
            out[a:b] = True
        a = max(b, a + 1)
    return out


class Aligner:
    def __init__(self, folder, device=None):
        import torch
        from transformers import Wav2Vec2ForCTC
        self.torch = torch
        self.device = device or ("cuda" if torch.cuda.is_available() else "cpu")
        self.model = Wav2Vec2ForCTC.from_pretrained(folder).to(self.device).eval()
        with open(os.path.join(folder, "vocab.json"), encoding="utf-8") as f:
            self.vocab = json.load(f)
        self.blank = self.model.config.pad_token_id
        self.sep = self.vocab["|"]
        self.unk = self.vocab.get("[UNK]", self.vocab.get("<unk>", self.blank))

    def syllables(self, x16k, words):
        """[(start_s, end_s, score)] for every syllable of every word, in order."""
        import torchaudio.functional as F
        torch = self.torch
        v = torch.from_numpy(x16k.copy()).to(self.device)
        v = (v - v.mean()) / (v.std() + 1e-7)
        with torch.inference_mode():
            logp = self.model(v[None]).logits.log_softmax(-1).float().cpu()
        logp = logp.clone()  # normal tensor: edited below
        targets, is_syllable = [], []
        for i, w in enumerate(words):
            if i:
                targets.append(self.sep)
                is_syllable.append(False)
            for c in w:
                targets.append(self.vocab.get(c, self.unk))
                is_syllable.append(True)
        if logp.shape[1] < len(targets):
            raise ValueError("audio too short for the text")
        # No syllable may sit inside a pause: an unsure one (score ~0) would otherwise land in the
        # silence between sentences and stretch its neighbour across it.
        quiet = torch.from_numpy(silent_frames(x16k, logp.shape[1]))
        keep = torch.zeros(logp.shape[2], dtype=torch.bool)
        keep[[self.blank, self.sep]] = True
        logp[0][quiet[:, None] & ~keep[None, :]] = -30.0
        path, scores = F.forced_align(logp, torch.tensor([targets]), blank=self.blank)
        spans = F.merge_tokens(path[0], scores[0].exp(), blank=self.blank)
        assert len(spans) == len(targets)
        return [(s.start * HOP, s.end * HOP, s.score) for s, keep in zip(spans, is_syllable) if keep]


def _energy_end(x, sr, start, limit, floor, gap=0.15):
    """Where the voice of a word-final syllable ends: the last 10 ms block above `floor` before the first
    pause of `gap` seconds (so the onset of the next word, which can precede its CTC spike, is not taken)."""
    import numpy as np
    n, end = int(0.01 * sr), start
    for a in range(int(start * sr), int(limit * sr) - n, n):
        if np.sqrt(np.mean(x[a:a + n] ** 2)) > floor:
            end = (a + n) / sr
        elif end > start and a / sr - end >= gap:
            break
    return end


def align(aligner, x, sr, text):
    """Returns {duration_s, words:[{word,start,end,score,syllables:[...]}], skipped}."""
    import compat
    import numpy as np
    spoken = g2p_ko.read_numbers(text)
    tokens, skipped = [], []
    for raw in spoken.split():
        hangul = "".join(c for c in raw if g2p_ko.is_hangul(c))
        other = "".join(c for c in raw if c.isalnum() and not g2p_ko.is_hangul(c))
        if other:
            skipped.append(other)
        if hangul:
            tokens.append((hangul, raw))
    if not tokens:
        raise ValueError("no Hangul to align")
    words = [t[0] for t in tokens]
    times = aligner.syllables(compat.resample(x, sr, 16000), words)
    duration = len(x) / sr
    floor = float(np.abs(x).max()) * 10 ** (-32 / 20)
    out, k = [], 0
    for i, (word, raw) in enumerate(tokens):
        sylls = []
        for j, c in enumerate(word):
            start, end, score = times[k]
            if j + 1 < len(word):  # CTC spikes are short: a syllable lasts until the next one starts or a pause
                end = max(end, _energy_end(x, sr, start, times[k + 1][0], floor))
            else:
                limit = times[k + 1][0] if k + 1 < len(times) else duration
                end = max(end, _energy_end(x, sr, start, limit, floor))
            sylls.append({"syllable": c, "start": round(start, 3), "end": round(max(end, start + HOP), 3),
                          "score": round(float(score), 3)})
            k += 1
        # Korean has no pause inside a word: a syllable placed after one, or on no sound at all (CTC can
        # emit the last one late, with a high score), belongs to the end of the previous one.
        for prev, cur in zip(sylls, sylls[1:]):
            tail = x[int(cur["start"] * sr):int(cur["end"] * sr)]
            mute = cur["start"] > prev["end"] and np.sqrt(np.mean(tail ** 2)) <= floor if len(tail) else True
            if cur["start"] - prev["end"] >= 0.15 or mute:
                mid = round((prev["start"] + prev["end"]) / 2, 3)
                cur["start"], cur["end"], prev["end"] = mid, max(prev["end"], mid + HOP), mid
        out.append({"word": word, "text": raw, "start": sylls[0]["start"], "end": sylls[-1]["end"],
                    "score": round(sum(s["score"] for s in sylls) / len(sylls), 3), "syllables": sylls})
    return {"duration_s": round(duration, 3), "words": out, "skipped": skipped}


def srt_cues(words, max_chars=22):
    cues, cur = [], []
    for w in words:
        if cur and sum(len(c["text"]) + 1 for c in cur) + len(w["text"]) > max_chars:
            cues.append(cur)
            cur = []
        cur.append(w)
        if w["text"][-1] in ".?!…":
            cues.append(cur)
            cur = []
    if cur:
        cues.append(cur)
    return [(c[0]["start"], c[-1]["end"], " ".join(w["text"] for w in c)) for c in cues]


def _stamp(t):
    ms = int(round(t * 1000))
    return f"{ms // 3600000:02}:{ms // 60000 % 60:02}:{ms // 1000 % 60:02},{ms % 1000:03}"


# Viseme poses and blending mirror engine/facial/src/viseme_tables.cpp / viseme_bake.cpp (our own code);
# the difference is that the phoneme times come from the CTC alignment instead of the acoustic Viterbi.
_CLASS = {"p": "PP", "m": "PP", "t": "DD", "n": "DD", "l": "DD", "ɾ": "DD", "k": "kk", "ŋ": "kk", "h": "kk",
          "ʧ": "CH", "s": "SS", "j": "I", "w": "U", "a": "aa", "ʌ": "aa", "ɛ": "E", "e": "E", "i": "I",
          "o": "O", "u": "U", "ə": "@"}
_LR = lambda name, v: {name + "Left": v, name + "Right": v}  # noqa: E731
_POSE = {
    "PP": {**_LR("mouthPress", .45), "mouthRollLower": .12, "mouthRollUpper": .08},
    "DD": {"jawOpen": .16, **_LR("mouthStretch", .12)},
    "kk": {"jawOpen": .22, **_LR("mouthStretch", .08)},
    "CH": {"jawOpen": .14, "mouthFunnel": .5, "mouthPucker": .2, "mouthShrugUpper": .2},
    "SS": {"jawOpen": .06, **_LR("mouthStretch", .28), **_LR("mouthSmile", .1)},
    "aa": {"jawOpen": .58, **_LR("mouthLowerDown", .15)},
    "E": {"jawOpen": .36, **_LR("mouthStretch", .25), **_LR("mouthUpperUp", .1)},
    "I": {"jawOpen": .18, **_LR("mouthSmile", .3), **_LR("mouthStretch", .22)},
    "O": {"jawOpen": .42, "mouthFunnel": .45, "mouthPucker": .2},
    "U": {"jawOpen": .15, "mouthPucker": .65, "mouthFunnel": .25},
    "@": {"jawOpen": .28}, "sil": {}}
_DOMINANCE = {"PP": 3.0, "U": 1.4, "O": 1.4, "CH": 1.4, "aa": 1.0, "E": 1.0, "I": 1.0, "@": 1.0, "sil": 0.8}


def phoneme_spans(words):
    spans, t = [], 0.0
    for w in words:
        for syl, phones in zip(w["syllables"], g2p_ko.syllable_phonemes(w["word"])):
            if syl["start"] - t > 0.06:
                spans.append(("_", "sil", t, syl["start"]))
            total, a = sum(p[1] for p in phones), syl["start"]
            for sym, weight in phones:
                b = a + (syl["end"] - syl["start"]) * weight / total
                spans.append((sym, _CLASS[sym], a, b))
                a = b
            t = syl["end"]
    return spans


def facial_clip(result, x, sr, name, audio, fps=30.0, lead=0.03):
    import numpy as np
    spans = phoneme_spans(result["words"])
    spans.append(("_", "sil", spans[-1][3], result["duration_s"]))
    hop = int(0.01 * sr)
    db = np.array([10 * math.log10(float(np.mean(x[a:a + hop * 2] ** 2)) + 1e-10) for a in range(0, len(x), hop)])
    lo, hi = np.percentile(db, 10), np.percentile(db, 98)
    env = np.clip((db - lo) / max(1.0, hi - lo), 0, 1)
    frames = []
    for k in range(int(result["duration_s"] * fps) + 1):
        t = k / fps + lead
        w, total, lips = {}, 0.0, 0.0
        for _, vis, a, b in spans:
            dist = max(0.0, abs(t - (a + b) / 2) - 0.3 * (b - a))
            if dist > 0.4:
                continue
            d = _DOMINANCE.get(vis, 0.6) * math.exp(-14.0 * dist)
            total += d
            lips += d if vis == "PP" else 0.0
            for ch, v in _POSE[vis].items():
                w[ch] = w.get(ch, 0.0) + d * v
        if total:
            w = {ch: v / total for ch, v in w.items()}
        jaw = w.get("jawOpen", 0.0) * (0.5 + 0.5 * min(1.3, 1.3 * float(env[min(len(env) - 1, int(t / 0.01))])))
        w["jawOpen"] = jaw
        if total:
            w["mouthClose"] = jaw * min(1.0, lips / total * 1.4)
        frames.append(w)
    tracks = []
    for ch in sorted({c for f in frames for c in f}):
        v = [round(min(1.0, max(0.0, f.get(ch, 0.0))), 4) for f in frames]
        if max(v) <= 0.01:
            continue
        keys = [0]
        for i in range(2, len(v)):  # drop keys that linear interpolation reproduces within 0.01
            a = keys[-1]
            if any(abs(v[a] + (v[i] - v[a]) * (j - a) / (i - a) - v[j]) > 0.01 for j in range(a + 1, i)):
                keys.append(i - 1)
        if len(v) > 1:
            keys.append(len(v) - 1)
        tracks.append({"channel": ch, "keys": [[round(i / fps, 4), v[i]] for i in keys]})
    return {"version": 1, "name": name, "source": "tts-ko-ctc", "interp": "linear",
            "duration_s": round(max(result["duration_s"], (len(frames) - 1) / fps), 4), "fps": fps,
            "audio": audio, "emotions": [], "tracks": tracks}


def write_outputs(aligner, wav, text):
    import compat
    x, sr = compat.read_wav(wav)
    result = align(aligner, x, sr, text)
    result.update(audio=os.path.basename(wav), text=text)
    base = os.path.splitext(wav)[0]
    with open(base + ".align.json", "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=1)
    with open(base + ".srt", "w", encoding="utf-8") as f:
        for i, (a, b, line) in enumerate(srt_cues(result["words"]), 1):
            f.write(f"{i}\n{_stamp(a)} --> {_stamp(b)}\n{line}\n\n")
    clip = facial_clip(result, x, sr, os.path.basename(base), os.path.basename(wav))
    with open(base + ".yfacial.json", "w", encoding="utf-8") as f:
        json.dump(clip, f, ensure_ascii=False)
    return result


def align_files(pairs):
    from tts_ko import pack_dir
    aligner = Aligner(os.path.join(pack_dir(), "aligner_ko"))
    for wav, text in pairs:
        r = write_outputs(aligner, wav, text)
        if r["skipped"]:
            print(f"warning: not Hangul, left out of the timestamps: {' '.join(r['skipped'])}", file=sys.stderr)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Korean forced alignment -> .align.json / .srt / .yfacial.json")
    ap.add_argument("wav")
    ap.add_argument("--text", required=True)
    a = ap.parse_args(argv)
    from tts_ko import env_python
    python = env_python("cosyvoice3")
    if not os.path.exists(python):
        print("run `yunreal setup --packs tts-ko` first", file=sys.stderr)
        return 2
    if os.path.normcase(sys.prefix) != os.path.normcase(os.path.dirname(os.path.dirname(python))):
        child = dict(os.environ, HF_HUB_OFFLINE="1", PYTHONUTF8="1")
        return subprocess.call([python, "-P", os.path.abspath(__file__), *(argv or sys.argv[1:])], env=child)
    import compat
    compat.install("qwen3")  # only the offline shims; the aligner needs transformers + torchaudio
    align_files([(a.wav, a.text)])
    return 0


if __name__ == "__main__":
    sys.exit(main())
