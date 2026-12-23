"""E5 WAV gate over every generated WAV, and facial.play of an aligned clip. Needs the release player
built with -DYR_ENABLE_AUDIO_GEN=ON. usage: g3c_engine.py <wav dir> <aligned base> <results dir> <shots dir>
"""
import glob
import json
import os
import shutil
import sys

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "scripts"))
import quality_gate as qg  # noqa: E402

wav_dir, aligned, res, shots = sys.argv[1:5]
WORK = "build/g3c"
SCENE = "samples/skyline42/skyline42_f2a_face.yun.scene.json"
PROJECT = os.path.dirname(os.path.join(REPO, SCENE))  # tool input paths are relative to the scene's project
TMP = "g3c_tmp"
os.makedirs(os.path.join(PROJECT, TMP), exist_ok=True)
s = qg.Session(qg.DEFAULT_EXE, SCENE, os.path.join(REPO, WORK, "player.log"))
try:
    rows = []
    for path in sorted(glob.glob(os.path.join(wav_dir, "g3c_*.wav"))):
        rel = f"{TMP}/{os.path.basename(path)}"
        shutil.copy2(path, os.path.join(PROJECT, rel))
        r = s.call("audio.verify_wav", {"path": rel})
        report = r.get("report", r)
        rows.append({"file": os.path.basename(path), "pass": report.get("pass"), "failures": report.get("failures"),
                     "lufs": report.get("loudness_lufs"), "true_peak_dbtp": report.get("true_peak_dbtp")})
    failed = [r for r in rows if not r["pass"]]
    with open(os.path.join(res, "wav_gate.json"), "w", encoding="utf-8") as f:
        json.dump({"checked": len(rows), "failed": failed, "rows": rows}, f, indent=1)
    print("wav gate:", len(rows), "checked,", len(failed), "failed", [(r["file"], r["failures"]) for r in failed][:8])

    shutil.copy2(aligned + ".yfacial.json", os.path.join(PROJECT, TMP, "line.yfacial.json"))
    with open(aligned + ".align.json", encoding="utf-8") as f:
        words = json.load(f)["words"]
    s.call("character.drive", {"lod": "full"})
    s.call("render.profile_frame", {"frames": 1, "warmup_frames": 0})
    tiles = []
    # held poses (speed 0): the pause between the sentences, then open vowels of the line
    pause = (words[2]["end"] + words[3]["start"]) / 2
    picks = [("pause", pause)] + [(w["syllables"][i]["syllable"], (w["syllables"][i]["start"] + w["syllables"][i]["end"]) / 2)
                                  for w, i in ((words[0], 0), (words[1], 1), (words[3], 0))]
    played = None
    for label, t in picks:
        played = s.call("facial.play", {"clip": f"{TMP}/line.yfacial.json", "start_s": t, "speed": 0, "fade_in_s": 0})
        s.call("sim.step", {"steps": 2})
        out = f"{WORK}/cap/{len(tiles)}"
        s.call("render.capture_aov", {"width": 1920, "height": 1080, "aovs": ["lit"], "frames": 24, "output_dir": out,
                                      "camera_entity": "FaceCam"})
        png = os.path.join(REPO, out, next(f for f in sorted(os.listdir(os.path.join(REPO, out))) if f.endswith(".png")))
        tile = Image.open(png).convert("RGB").crop((660, 420, 1260, 900)).resize((300, 240))
        d = ImageDraw.Draw(tile)
        d.rectangle((0, 0, 92, 18), fill=(0, 0, 0))
        d.text((5, 3), f"{['pause', 'syl1', 'syl2', 'syl3'][len(tiles)]} {t:.2f}s", fill=(255, 255, 255))
        tiles.append(tile)
    sheet = Image.new("RGB", (1200, 240))
    for i, t in enumerate(tiles):
        sheet.paste(t, (300 * i, 0))
    sheet.save(os.path.join(shots, "g3c_engine_lipsync.jpg"), quality=90)
    errors = s.validation_errors()
    with open(os.path.join(res, "engine.json"), "w", encoding="utf-8") as f:
        json.dump({"facial_play": played, "picks": picks, "validation_errors": errors}, f, ensure_ascii=False, indent=1)
    print("facial.play ok:", str(played)[:300], "validation errors:", errors)
finally:
    s.close()
    shutil.rmtree(os.path.join(PROJECT, TMP), ignore_errors=True)
