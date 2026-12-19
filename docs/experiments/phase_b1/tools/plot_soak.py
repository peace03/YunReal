"""소크 결과(soak_os.csv, soak_engine.csv)를 시간 축 꺾은선 그래프 한 장(PNG)으로 그린다(Pillow 만 사용).
python plot_soak.py <out.png> <라벨>=<soak 디렉터리> [<라벨>=<디렉터리> ...]"""
import csv
import os
import sys
from PIL import Image, ImageDraw, ImageFont

out = sys.argv[1]
runs = [a.split("=", 1) for a in sys.argv[2:]]
try:
    font = ImageFont.truetype("malgun.ttf", 15)
    big = ImageFont.truetype("malgun.ttf", 18)
except OSError:
    font = big = ImageFont.load_default()
COLORS = [(40, 110, 220), (220, 90, 40), (40, 160, 90), (150, 60, 170)]


def load(path):
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8") as f:
        return [{k: float(v) for k, v in r.items() if v not in ("", None)} for r in csv.DictReader(f)]


data = [(label, load(os.path.join(d, "soak_os.csv")), load(os.path.join(d, "soak_engine.csv"))) for label, d in runs]
panels = [("작업 집합 (MB)", "os", "ws_mb"), ("전용 바이트 (MB)", "os", "private_mb"),
          ("GPU 프로세스 전용 메모리 (MB)", "os", "gpu_dedicated_mb"), ("핸들 수", "os", "handles"),
          ("엔진 VRAM 사용 (MB, memory_budget)", "eng", "vram_mb"), ("바인딩 셋 캐시 / 텍스처 / 버퍼", "eng", "multi")]
W, H, PW, PH = 1400, 960, 640, 260
img = Image.new("RGB", (W, H), (255, 255, 255))
d = ImageDraw.Draw(img)
for pi, (title, src, key) in enumerate(panels):
    x0, y0 = 60 + (pi % 2) * 700, 40 + (pi // 2) * 310
    d.text((x0, y0 - 28), title, fill=(20, 20, 20), font=big)
    series = []
    for ri, (label, os_rows, eng_rows) in enumerate(data):
        if src == "os":
            series.append((label, COLORS[ri], [(r["t_s"], r[key]) for r in os_rows if key in r and "t_s" in r]))
        elif not eng_rows:
            continue  # 수정 전 빌드에는 엔진 [soak] 계측이 없다
        elif key == "multi":
            for k, c in (("binding_sets", 0), ("textures", 1), ("buffers", 2)):
                series.append((f"{label} {k}", COLORS[c], [(r["frame"], r[k]) for r in eng_rows if k in r]))
        else:
            series.append((label, COLORS[ri], [(r["frame"], r[key]) for r in eng_rows if key in r]))
    pts = [p for _, _, s in series for p in s]
    d.rectangle([x0, y0, x0 + PW, y0 + PH], outline=(180, 180, 180))
    if not pts:
        d.text((x0 + 10, y0 + 10), "데이터 없음(수정 전 빌드에는 엔진 계측 없음)", fill=(120, 120, 120), font=font)
        continue
    tmax = max(p[0] for p in pts) or 1.0
    vmin, vmax = min(p[1] for p in pts), max(p[1] for p in pts)
    if vmax - vmin < 1e-6:
        vmax += 1.0
    pad = (vmax - vmin) * 0.1
    vmin, vmax = max(0.0, vmin - pad), vmax + pad
    for frac in (0.0, 0.5, 1.0):
        v = vmin + (vmax - vmin) * frac
        y = y0 + PH - frac * PH
        d.text((x0 - 55, y - 8), f"{v:.0f}", fill=(90, 90, 90), font=font)
    if src == "os":
        for m in range(0, int(tmax // 60) + 1, 2):
            x = x0 + m * 60 / tmax * PW
            d.line([x, y0 + PH, x, y0 + PH + 4], fill=(120, 120, 120))
            d.text((x - 8, y0 + PH + 6), f"{m}분", fill=(90, 90, 90), font=font)
    else:
        for f in range(0, int(tmax) + 1, 10000):
            x = x0 + f / tmax * PW
            d.line([x, y0 + PH, x, y0 + PH + 4], fill=(120, 120, 120))
            d.text((x - 8, y0 + PH + 6), f"{f // 1000}k 프레임", fill=(90, 90, 90), font=font)
    for li, (label, color, s) in enumerate(series):
        if len(s) >= 2:
            d.line([(x0 + t / tmax * PW, y0 + PH - (v - vmin) / (vmax - vmin) * PH) for t, v in s], fill=color, width=2)
        d.text((x0 + 8, y0 + 6 + li * 18), label, fill=color, font=font)
img.save(out)
