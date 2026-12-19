# Item 181: shots/ from the captures in out/cap (run_caps steps) and the numbers in results/.
#   python -P docs/experiments/phase_b3/tools/make_shots.py
import json
import os

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
B3 = os.path.abspath(os.path.join(HERE, ".."))
CAP, RES, SHOTS = (os.path.join(B3, d) for d in ("out/cap", "results", "shots"))
FONT = "C:/Windows/Fonts/malgun.ttf"
LABEL = {"none": "맑음(기본, 원본과 비트 동일)", "rain": "비", "fog": "안개", "wind": "강풍", "storm": "폭풍(비+강풍)"}


def font(size):
    return ImageFont.truetype(FONT, size)


def tile(path, label, size=(960, 540)):
    im = Image.open(path).convert("RGB").resize(size, Image.LANCZOS)
    d = ImageDraw.Draw(im)
    d.rectangle((0, 0, 20 + 15 * len(label), 34), fill=(0, 0, 0))
    d.text((10, 4), label, fill=(255, 255, 255), font=font(20))
    return im


def sheet(cam):
    tags = ["none", "rain", "fog", "wind", "storm"]
    tiles = [tile(os.path.join(CAP, t, cam, "lit.png"), LABEL[t]) for t in tags]
    out = Image.new("RGB", (960 * 2, 540 * 3), (16, 16, 16))
    for i, t in enumerate(tiles):
        out.paste(t, ((i % 2) * 960, (i // 2) * 540))
    out.save(os.path.join(SHOTS, f"weather_states_{cam}.jpg"), quality=88)


def crop_pair(name, a, b, box, la, lb):
    ia = Image.open(a).convert("RGB").crop(box)
    ib = Image.open(b).convert("RGB").crop(box)
    w, h = ia.size
    out = Image.new("RGB", (w * 2, h))
    out.paste(ia, (0, 0))
    out.paste(ib, (w, 0))
    d = ImageDraw.Draw(out)
    for x, lab in ((0, la), (w, lb)):
        d.rectangle((x, 0, x + 20 + 15 * len(lab), 34), fill=(0, 0, 0))
        d.text((x + 10, 4), lab, fill=(255, 255, 255), font=font(20))
    out.save(os.path.join(SHOTS, name), quality=90)


def blend_strip():
    tags = [("none/player", "비 0%"), ("rain_25", "25%"), ("rain_50", "50%"), ("rain_75", "75%"), ("rain/player", "100%")]
    paths = [(os.path.join(CAP, t, "player", "lit.png") if "/" not in t else os.path.join(CAP, t, "lit.png"), lab)
             for t, lab in tags]
    if not all(os.path.isfile(p) for p, _ in paths):
        return
    tiles = [tile(p, lab, (640, 360)) for p, lab in paths]
    out = Image.new("RGB", (640 * 5, 360))
    for i, t in enumerate(tiles):
        out.paste(t, (i * 640, 0))
    out.save(os.path.join(SHOTS, "weather_rain_intensity_strip.jpg"), quality=88)


def p50_chart():
    path = os.path.join(RES, "weather_p50.json")
    if not os.path.isfile(path):
        return
    d = json.load(open(path, encoding="utf-8"))
    names = ["base_clear", "new_clear", "new_rain", "new_fog", "new_wind", "new_storm"]
    labels = ["기준 맑음", "맑음", "비", "안개", "강풍", "폭풍"]
    runs = [[r["p50_ms"] for r in d["variants"][n]] for n in names]
    W, H, M = 1200, 560, 90
    img = Image.new("RGB", (W, H), (250, 250, 248))
    dr = ImageDraw.Draw(img)
    dr.text((M, 20), "경로 D D12 1080p p50 (600프레임 예열 + 300프레임, 번갈아 3회, 점 = 각 회, 막대 = 중앙값)",
            fill=(30, 30, 30), font=font(20))
    lo, hi = 12.0, 16.0
    x0, y0, x1, y1 = M, 70, W - 40, H - 70
    to_y = lambda v: y1 - (y1 - y0) * (v - lo) / (hi - lo)  # noqa: E731
    for v in (12, 13, 14, 15, 16):
        dr.line([(x0, to_y(v)), (x1, to_y(v))], fill=(220, 220, 215))
        dr.text((30, to_y(v) - 10), f"{v} ms", fill=(30, 30, 30), font=font(14))
    dr.line([(x0, to_y(15.0)), (x1, to_y(15.0))], fill=(200, 60, 50), width=2)
    dr.text((x0 + 10, to_y(15.0) - 24), "가드레일 15.0 ms", fill=(200, 60, 50), font=font(14))
    gw = (x1 - x0) / len(names)
    for i, (lab, vals) in enumerate(zip(labels, runs)):
        cx = x0 + gw * (i + 0.5)
        med = sorted(vals)[len(vals) // 2]
        color = (150, 150, 150) if i == 0 else (60, 120, 190)
        dr.rectangle((cx - gw * 0.3, to_y(med), cx + gw * 0.3, y1), fill=color)
        for v in vals:
            dr.ellipse((cx - 4, to_y(v) - 4, cx + 4, to_y(v) + 4), fill=(30, 30, 30))
        dr.text((cx - 30, to_y(med) - 26), f"{med:.2f}", fill=(30, 30, 30), font=font(16))
        dr.text((cx - 30, y1 + 10), lab, fill=(30, 30, 30), font=font(16))
    img.save(os.path.join(SHOTS, "weather_p50_1080p.png"))


def main():
    os.makedirs(SHOTS, exist_ok=True)
    for cam in ("player", "review_cam"):
        sheet(cam)
    crop_pair("rain_streaks_review_cam_crop.jpg", os.path.join(CAP, "none/review_cam/lit.png"),
              os.path.join(CAP, "rain/review_cam/lit.png"), (0, 0, 800, 700), "맑음", "비(빗줄기, 젖음, 흐린 하늘)")
    blend_strip()
    p50_chart()
    print("shots:", sorted(os.listdir(SHOTS)))


if __name__ == "__main__":
    main()
