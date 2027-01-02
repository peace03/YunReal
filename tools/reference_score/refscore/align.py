"""見本に対して、いまの絵が、絵全体としてどれだけずれているかを測る（大きさ、横、縦）。部品ごとのずれは見ない

ずれは「いまの絵が、見本より何倍大きく、何画素右・何画素下にあるか」。画素は見本の画素、大きさは絵の真ん中を中心にした倍率。
絵を重ねて、色の差の2乗の合計がいちばん小さくなる所を探す。回転と、縦横べつべつの伸び縮みは、探さない"""
import numpy as np
from PIL import Image

from refscore.measure import smooth, to_lab

STEP = 1.0025                                                     # 大きさを探す、いちばん細かい刻み
ROUNDS = ((160, 8, 18, .25), (400, 2, 4, .02), (800, 1, 2, .006))  # 長い辺、大きさの刻み（STEP の何乗か）、前後に何刻み、位置を探す広さ（長い辺に対する割合）
SHIFT, SIZE, GAIN = .004, .01, .05                                # 知らせる境目。位置（長い辺に対する割合）、大きさ、直した時に色の差がどれだけ減るか


def frame(im, size, scale=1, x=0, y=0, room=0):
    """ずれ（scale, x, y）を打ち消して、見本の大きさ size の枠に写した絵。まわりに room 画素の余白をつける。はみ出す所は、ふちの色をのばす"""
    w, h = size; k = min(im.width / w, im.height / h) * scale      # 見本の1画素が、いまの絵の何画素か
    box = [im.width / 2 + (sx * (w / 2 + room) + x / scale) * k for sx in (-1, 1)] + [im.height / 2 + (sy * (h / 2 + room) + y / scale) * k for sy in (-1, 1)]
    pad = max(int(np.ceil(max(-box[0], box[1] - im.width, -box[2], box[3] - im.height, 0))) + 1, 1)
    big = Image.fromarray(np.pad(np.asarray(im), [(pad, pad), (pad, pad), (0, 0)], 'edge'))
    return big.resize((w + 2 * room, h + 2 * room), Image.LANCZOS, box=(box[0] + pad, box[2] + pad, box[1] + pad, box[3] + pad))


def gaps(a, b, room):
    """a を、余白つきの b の上で動かした時の、色の差の2乗の平均。真ん中が、動かさない所"""
    h, w = a.shape[:2]; H, W = b.shape[:2]; out = np.zeros((2 * room + 1, 2 * room + 1)); one = np.conj(np.fft.rfft2(np.ones((h, w)), (H, W), axes=(0, 1)))
    for c in range(3):
        cut = lambda f: np.fft.irfft2(f, (H, W), axes=(0, 1))[:2 * room + 1, :2 * room + 1]
        out += (a[..., c] ** 2).sum() - 2 * cut(np.fft.rfft2(b[..., c]) * np.conj(np.fft.rfft2(a[..., c], (H, W), axes=(0, 1)))) + cut(np.fft.rfft2(b[..., c] ** 2) * one)
    return out / (h * w)


def find(ref, now):
    """ref と now は PIL の絵（RGB）。返すのは dict(scale, x, y, gain, off)。gain = 直すと色の差が何割減るか、off = 直すほどのずれか"""
    k, x, y = 0, 0., 0.; full = max(ref.size); lab = lambda im: to_lab(smooth(np.asarray(im, float) / 255, 1))
    for long, step, wide, far in ROUNDS:
        f = min(long / full, 1); size = tuple(max(round(n * f), 8) for n in ref.size); a = lab(ref.resize(size, Image.LANCZOS)); room = max(round(max(size) * far), 2); best = None
        for q in range(k - step * wide, k + step * wide + 1, step):
            g = gaps(a, lab(frame(now, size, STEP ** q, x * f, y * f, room)), room); i, j = np.unravel_index(g.argmin(), g.shape)
            if best is None or g[i, j] < best[0] - 1e-9: best = (g[i, j], q, x + (j - room) / f * STEP ** q, y + (i - room) / f * STEP ** q)
        _, k, x, y = best
    zero = gaps(a, lab(frame(now, size, 1, 0, 0, 2)), 2)[2, 2]; s = STEP ** k; gain = float(1 - best[0] / max(zero, 1e-9)) if zero > 1e-6 else 0.
    return dict(scale=round(s, 4), x=round(float(x), 1), y=round(float(y), 1), gain=round(gain, 3), off=bool(gain > GAIN and (max(abs(x), abs(y)) > SHIFT * full or abs(s - 1) > SIZE)))


def words(d):
    """ずれを、言葉にする"""
    out = [f"{abs(d['x']):.0f}画素{'右' if d['x'] > 0 else '左'}"] if abs(d['x']) >= .5 else []
    if abs(d['y']) >= .5: out.append(f"{abs(d['y']):.0f}画素{'下' if d['y'] > 0 else '上'}")
    if abs(d['scale'] - 1) >= .002: out.append(f"大きさ{d['scale']:.3f}倍")
    return '、'.join(out) or 'ずれなし'
