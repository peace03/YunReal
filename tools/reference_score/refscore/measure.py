"""見本を100点として、いまの絵の「形」と「色」を測る。view/core.js と同じ計算（tests/ で、同じ点になることを確かめている）

絵は、縦 x 横 x 3 の sRGB（0〜1）。範囲（area）は、次の辞書。
  points  囲んだ角の座標 [[x, y], ...]。見本の画素
  part    部品の色（'#rrggbb'）。1つもなければ、範囲の中を全部比べる
  other   部品ではない色。肌、背景、となりの部品など
  blur    色を比べる前のならし。毛や布は 6、肌のように平らな所は 2.5"""
import math

import numpy as np

SIZE = 1500                                 # ならしの広さは、長い辺が 1500 画素の絵で決めた。大きさに合わせて伸び縮みさせる
FINE = 1.2                                  # 部品を見分ける前の、細かいならし
STEEP = 4                                   # 色の差（ΔE）1 につき、何点ひくか


def ramp(s):
    """重みの列。広さ s の、つりがね形"""
    r = max(math.ceil(3 * s), 1); w = np.exp(-.5 * (np.arange(-r, r + 1) / s) ** 2)
    return w / w.sum()


def smooth(a, s):
    w = ramp(s); r = len(w) // 2
    for ax in (0, 1):
        p = np.pad(a, [(r, r) if k == ax else (0, 0) for k in range(3)], 'reflect'); n = a.shape[ax]
        a = sum(v * np.take(p, range(i, i + n), ax) for i, v in enumerate(w))
    return a


def to_lab(a):
    """人の目の感じ方に近い色の数字（CIE Lab、D65）"""
    a = np.asarray(a, float)
    v = np.where(a > .04045, ((a + .055) / 1.055) ** 2.4, a / 12.92)
    x = v @ np.array([[.412453, .212671, .019334], [.357580, .715160, .119193], [.180423, .072169, .950227]]) / [.950456, 1, 1.088754]
    f = np.where(x > .008856, np.cbrt(x), 7.787 * x + 16 / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)


def hexes(cs):
    return to_lab(np.array([[int(c[i:i + 2], 16) / 255 for i in (1, 3, 5)] for c in cs]))


def inside(points, x0, y0, w, h):
    """囲んだ範囲の中か（画素の真ん中で決める）"""
    x = np.arange(x0, x0 + w)[None] + .5; y = np.arange(y0, y0 + h)[:, None] + .5; z = np.zeros((h, w), bool)
    for (ax, ay), (bx, by) in zip(points, points[1:] + points[:1]):
        if ay != by: z ^= ((ay > y) != (by > y)) & (x < (bx - ax) * (y - ay) / (by - ay) + ax)
    return z


def is_part(lab, part, other):
    """部品の色と、部品でない色の、どちらに近いか"""
    near = lambda cs: np.min([((lab - c) ** 2).sum(-1) for c in hexes(cs)], 0)
    return near(part) < near(other)


def shift(a, b):
    """ふちのずれ（画素）。左右は右が＋、上下は下が＋"""
    out = {}
    for ax, first, last in ((1, 'left', 'right'), (0, 'top', 'bottom')):
        n = a.shape[ax]; both = a.any(ax) & b.any(ax)
        lo = lambda m: m.argmax(ax); hi = lambda m: n - 1 - np.flip(m, ax).argmax(ax)
        for k, f in ((first, lo), (last, hi)): out[k] = float(np.median((f(b) - f(a))[both])) if both.any() else None
    return out


def measure(ref, now, area):
    """点と、直す手がかり。ref と now は同じ大きさ"""
    H, W = ref.shape[:2]; k = max(H, W) / SIZE; fine, wide = FINE * k, area.get('blur', 6) * k
    pts = [tuple(p) for p in area['points']]; pad = math.ceil(3 * max(fine, wide)) + 2
    xs, ys = zip(*pts)
    x0, y0 = max(math.floor(min(xs)) - pad, 0), max(math.floor(min(ys)) - pad, 0)
    x1, y1 = min(math.ceil(max(xs)) + pad, W), min(math.ceil(max(ys)) + pad, H)
    a, b = (np.asarray(i[y0:y1, x0:x1], float) for i in (ref, now)); z = inside(pts, x0, y0, x1 - x0, y1 - y0)
    if area.get('part'):
        if not area.get('other'): raise ValueError(f"「{area['name']}」に、部品でない色（other）がない")
        A, B = (is_part(to_lab(smooth(i, fine)), area['part'], area['other']) & z for i in (a, b)); shape = True
    else: A, B, shape = z, z, False
    both, either = A & B, A | B
    r = dict(shape=None, color=None, light=None, red=None, yellow=None, left=None, right=None, top=None, bottom=None)
    if shape and A.any(): r['shape'] = 100 * both.sum() / either.sum(); r.update(shift(A, B))
    if both.any():
        d = (to_lab(smooth(b, wide)) - to_lab(smooth(a, wide)))[both]
        r['color'] = max(100 - STEEP * np.linalg.norm(d, axis=1).mean(), 0); r['light'], r['red'], r['yellow'] = d.mean(0)
    elif A.any(): r['color'] = 0.
    return {k: None if v is None else float(v) for k, v in r.items()}, dict(box=(x0, y0, x1, y1), ref=A, now=B, area=z, whole=not shape)


def points(r):
    """その場所の点（形と色の、低いほう）"""
    v = [r[k] for k in ('shape', 'color') if r[k] is not None]
    return min(v) if v else None


def advice(r):
    """直す手がかりを、言葉にする"""
    out = []
    if r['shape'] is None and r['color'] is None: return ['見本の中に、部品の色が見つからない']
    for k, name, plus, minus in (('left', '左のふち', '右', '左'), ('right', '右のふち', '右', '左'), ('top', '上のふち', '下', '上'), ('bottom', '下のふち', '下', '上')):
        if r[k] is not None and abs(r[k]) >= 2: out.append(f"{name}が{abs(r[k]):.0f}画素{plus if r[k] > 0 else minus}")
    for k, plus, minus in (('light', '明るすぎる', '暗すぎる'), ('red', '赤みが強い', '赤みが足りない'), ('yellow', '黄みが強い', '黄みが足りない')):
        if r[k] is not None and abs(r[k]) >= 1.5: out.append(f"{plus if r[k] > 0 else minus}（{r[k]:+.1f}）")
    return out
