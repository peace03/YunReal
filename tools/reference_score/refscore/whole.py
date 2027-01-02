"""見本の絵を、色のまとまりで場所に分けて、絵全体に点をつける。view/whole.js と同じ計算

1 縮めた見本を、小さな粒（色と位置の近い画素のかたまり）に分ける
2 となりどうしで色の近い粒をつないで、場所にする
3 いまの絵の画素ごとに、見本のどの場所の続きかを、色と位置の近さで決める
4 場所ごとに、形（重なり）と色の差を出す"""
import heapq
import math

import numpy as np

from refscore.measure import STEEP, points, shift, smooth, to_lab

LONG = 800          # 長い辺を、この大きさまで縮めて測る
CELL = 12           # 粒の大きさ（縮めた絵の画素）
SOFT = 1.5          # 場所を分ける前のならし
JOIN = 2.4          # つなぐ強さ。大きいほど、場所は少なく大きくなる
LEAST = .0012       # これより小さい場所（絵全体に対する割合）は、となりへ入れる
THIN = 5            # これより細い場所（画素）は、輪郭のにじみとみて、となりへ入れる
REACH = 4           # いまの絵で、何粒先まで動いた部品を探すか
FAR = .4            # 1画素はなれることを、色の差いくつ分と数えるか
DRIFT = 15          # 部品の色が、見本からどこまでずれていても、同じ部品とみなすか
PLAIN = 4           # 背景の9割が、真ん中の色からこの差（ΔE）に収まっていれば、無地とみなす


def shrink(a):
    f = max(1, math.ceil(max(a.shape[:2]) / LONG)); h, w = (math.ceil(n / f) for n in a.shape[:2])
    p = np.pad(a, [(0, h * f - a.shape[0]), (0, w * f - a.shape[1]), (0, 0)], 'edge')
    return p.reshape(h, f, w, f, 3).mean((1, 3)), f


def grid(h, w): return max(1, math.floor(h / CELL + .5)), max(1, math.floor(w / CELL + .5))


def nearest(lab, C, P, reach, far, cell):
    """画素ごとに、いちばん近い粒の番号。C：粒の色、P：粒の場所（y, x）"""
    h, w = lab.shape[:2]; gh, gw = grid(h, w); y, x = np.mgrid[:h, :w]; best = np.full((h, w), np.inf); who = np.zeros((h, w), int); cy, cx = cell
    for dy in range(-reach, reach + 1):
        for dx in range(-reach, reach + 1):
            gy, gx = cy + dy, cx + dx; ok = (gy >= 0) & (gy < gh) & (gx >= 0) & (gx < gw); i = np.clip(gy, 0, gh - 1) * gw + np.clip(gx, 0, gw - 1)
            d = ((lab - C[i]) ** 2).sum(-1) + far * far * ((y - P[i, 0]) ** 2 + (x - P[i, 1]) ** 2); d[~ok] = np.inf
            m = d < best; best[m] = d[m]; who[m] = i[m]
    return who


def cells(h, w):
    gh, gw = grid(h, w); y, x = np.mgrid[:h, :w]; return y * gh // h, x * gw // w


def split(lab):
    """見本を場所に分ける。返すのは、粒の色と場所、粒ごとの場所の番号"""
    h, w = lab.shape[:2]; cell = cells(h, w); gh, gw = grid(h, w); n = gh * gw; who = cell[0] * gw + cell[1]; y, x = np.mgrid[:h, :w]
    C, P = np.zeros((n, 3)), np.zeros((n, 2))
    for turn in range(7):
        N = np.bincount(who.ravel(), minlength=n).astype(float); on = N > 0
        for q in range(3): C[on, q] = np.bincount(who.ravel(), lab[..., q].ravel(), n)[on] / N[on]
        for q, v in enumerate((y, x)): P[on, q] = np.bincount(who.ravel(), v.ravel(), n)[on] / N[on]
        if turn < 6: who = nearest(lab, C, P, 1, 1., cell)
    # つなぐ
    links = [{} for _ in range(n)]          # となりの番号 → 接している長さ
    for a, b in ((who[:, :-1], who[:, 1:]), (who[:-1], who[1:])):
        for (i, j), k in zip(*np.unique(np.stack([a[a != b], b[a != b]], 1), axis=0, return_counts=True)): i, j, k = int(i), int(j), int(k); links[i][j] = links[i].get(j, 0) + k; links[j][i] = links[j].get(i, 0) + k
    size, color, root, age = N.copy(), C.copy(), list(range(n)), [0] * n; total = h * w
    gap = lambda i, j: math.sqrt(sum((color[i] - color[j]) ** 2)); cost = lambda i, j: gap(i, j) * (size[i] * size[j] / (size[i] + size[j]) / total) ** .25
    heap = [(cost(i, j), i, j, 0, 0) for i in range(n) for j in links[i] if i < j]; heapq.heapify(heap)

    def join(i, j):      # j を i へ入れる
        color[i] = (color[i] * size[i] + color[j] * size[j]) / (size[i] + size[j]); size[i] += size[j]; size[j] = 0; root[j] = i; age[i] += 1; age[j] += 1
        for k, long in links[j].items():
            del links[k][j]
            if k != i: links[k][i] = links[i][k] = links[i].get(k, 0) + long
        links[j] = {}

    while heap:
        c, i, j, a, b = heapq.heappop(heap)
        if c > JOIN: break
        if age[i] != a or age[j] != b or root[i] != i or root[j] != j: continue
        join(i, j)
        for k in sorted(links[i]): p, q = min(i, k), max(i, k); heapq.heappush(heap, (cost(p, q), p, q, age[p], age[q]))
    slim = lambda i: 2 * size[i] / sum(links[i].values()) < THIN
    while True:          # 小さすぎる場所と細すぎる場所は、色の近いとなりへ
        few = [i for i in range(n) if root[i] == i and size[i] > 0 and links[i] and (size[i] < LEAST * total or slim(i))]
        if not few: break
        i = min(few, key=lambda i: (size[i], i)); j = min(links[i], key=lambda j: (gap(i, j), j)); join(min(i, j), max(i, j))

    def top(i):
        while root[i] != i: i = root[i]
        return i
    tops = [top(i) for i in range(n)]; order = sorted({t for t in tops if size[t] > 0}, key=lambda t: (-size[t], t)); num = {t: k for k, t in enumerate(order)}
    return C, P, np.array([num.get(t, 0) for t in tops])


HUES = ((48, '赤'), (85, 'だいだい'), (107, '黄'), (170, '緑'), (225, '青緑'), (312, '青'), (345, '紫'), (361, '赤'))


def word(c):
    """色の名前。言葉にしにくい色は、近い言い方で"""
    L, a, b = c; s = math.hypot(a, b); q = math.degrees(math.atan2(b, a)) % 360
    if s < 7: return '白' if L > 88 else '明るい灰' if L > 65 else '灰' if L > 35 else '黒'
    if L < 18: return '黒'
    if 40 <= q < 107 and s < 14 and L > 88: return 'クリーム色'
    if 20 <= q < 95 and s < 45: return ('肌色' if s < 30 else 'うすいだいだい') if L > 60 else '茶' if L > 32 else 'こげ茶'
    return next(n for d, n in HUES if q < d)


def name(ys, xs, h, w, c):
    if ys.min() == 0 and xs.min() == 0 and xs.max() == w - 1: return '背景の' + word(c)
    y, x = ys.mean() / h, xs.mean() / w
    return ('上' if y < 1 / 3 else '下' if y >= 2 / 3 else '中') + ('左' if x < 1 / 3 else '右' if x >= 2 / 3 else '央') + 'の' + word(c)


def spot(ys, xs):
    """その場所の真ん中に、いちばん近い画素（x, y）。点を書く所"""
    k = np.argmin((ys - ys.mean()) ** 2 + (xs - xs.mean()) ** 2); return [int(xs[k]), int(ys[k])]


def mean(rows):
    """絵全体の点。場所ごとの点（形と色の、低いほう）の平均。大きい場所ほど重く数える（面積の平方根）。すみの切れはしと顔を、同じ重さにしない。
    無地の背景は、いつも満点に近く、全体を高く見せるだけなので、数えない"""
    rows = [r for r in rows if not r.get('plain')] or rows
    w = [math.sqrt(r['area']) for r in rows]; return sum(points(r) * k for r, k in zip(rows, w)) / sum(w)


def measure(ref, now=None):
    """絵全体の点。返すのは、場所ごとの点の一覧と、場所の番号の絵（見本、いま）と、縮めた倍率"""
    a, f = shrink(np.asarray(ref, float)); lab = to_lab(smooth(a, SOFT)); h, w = lab.shape[:2]; cell = cells(h, w)
    C, P, group = split(lab); A = group[nearest(lab, C, P, REACH, FAR, cell)]; n = group.max() + 1; B = None
    if now is not None:
        b = to_lab(smooth(shrink(np.asarray(now, float))[0], SOFT)); off = np.zeros((n, 3))
        for g in range(n):
            z = A == g
            if z.any(): d = np.median((b - lab)[z], 0); off[g] = d * min(1, DRIFT / max(np.linalg.norm(d), 1e-9))      # 見本からの、色のずれ
        B = group[nearest(b, C + off[group], P, REACH, FAR, cell)]; wide = [to_lab(smooth(i, 6 * max(h, w) / 1500)) for i in (a, shrink(np.asarray(now, float))[0])]
    rows, used = [], {}
    for g in range(n):
        z = A == g
        if not z.any(): continue
        ys, xs = np.nonzero(z); t = name(ys, xs, h, w, lab[z].mean(0)); used[t] = used.get(t, 0) + 1
        plain = t.startswith('背景') and bool((np.linalg.norm(lab[z] - np.median(lab[z], 0), axis=1) > PLAIN).mean() < .1)
        r = dict(name=t if used[t] == 1 else f'{t}{used[t]}', id=g, area=float(z.mean()), plain=plain, spot=spot(ys, xs), shape=None, color=None, light=None, red=None, yellow=None, left=None, right=None, top=None, bottom=None)
        if now is not None:
            y = B == g; both = z & y; r['shape'] = float(100 * both.sum() / (z | y).sum()); r.update({k: None if v is None else v * f for k, v in shift(z, y).items()})
            on = both if both.sum() >= .2 * z.sum() else z; d = (wide[1] - wide[0])[on]      # 部品が見つからない時は、もとの場所の色を比べる
            r['color'] = float(max(100 - STEEP * np.linalg.norm(d, axis=1).mean(), 0)); r['light'], r['red'], r['yellow'] = map(float, d.mean(0))
        rows.append(r)
    return rows, A, B, f
