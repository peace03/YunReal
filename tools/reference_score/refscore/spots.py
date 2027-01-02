"""見本との色の差が大きい所を、場所の分け方に頼らずに、画素から直接探す

refscore/whole.py の点は「場所ごとに、良くなったか」を見る物。こちらは「どこから見ればよいか」を、差の大きい順に並べる物。
場所にまとめられて点に出にくい傷や、見本に無い物、足りない物も、色の差があれば出てくる。点には数えない"""
import numpy as np

from refscore.measure import smooth, to_lab
from refscore.whole import shrink, word

BLUR = .004         # 比べる前のならし（長い辺に対する割合）。輪郭が1画素ずれただけの所を、拾わない
GAP = 10            # 色の差（ΔE）が、これより大きい画素を拾う
OTHER = 18          # 色の差が、平均でこれより大きければ、色の呼び名で比べる


def opened(z):
    """1画素の点や、細い線を消す（3×3で、けずってから広げる）"""
    p = lambda i, fill: np.pad(i, 1, constant_values=fill); near = lambda i: [i[1 + y:i.shape[0] - 1 + y, 1 + x:i.shape[1] - 1 + x] for y in (-1, 0, 1) for x in (-1, 0, 1)]
    return np.any(near(p(np.all(near(p(z, True)), 0), False)), 0)


def lumps(z):
    """つながった画素（斜めも）に、同じ番号をつける。0 は、拾わなかった所"""
    h, w = z.shape; edge = np.diff(np.pad(z.astype('i1'), [(0, 0), (1, 1)]), axis=1); ys, x0 = np.nonzero(edge == 1); x1 = np.nonzero(edge == -1)[1]; root = list(range(len(ys)))      # 横にならんだ画素の列ごとにまとめて、上の行とつなぐ
    def top(i):
        while root[i] != i: root[i] = root[root[i]]; i = root[i]
        return i
    first = np.searchsorted(ys, np.arange(h + 1))
    for y in range(1, h):
        i, j = first[y - 1], first[y]
        while i < first[y] and j < first[y + 1]:
            if x0[i] <= x1[j] and x0[j] <= x1[i]: a, b = top(i), top(j); root[max(a, b)] = min(a, b)
            if x1[i] < x1[j]: i += 1
            else: j += 1
    num, out = {}, np.zeros((h, w), int)
    for i, (y, a, b) in enumerate(zip(ys, x0, x1)): out[y, a:b] = num.setdefault(top(i), len(num) + 1)
    return out, len(num)


def find(ref, now, A, rows, most=10):
    """差の大きい順の一覧と、色の差の絵（縮めた大きさ）と、拾った所の番号の絵。A と rows は whole.measure が返す、場所の番号の絵と、場所の一覧"""
    a, f = shrink(np.asarray(ref, float)); b = shrink(np.asarray(now, float))[0]; h, w = a.shape[:2]; raw = to_lab(a), to_lab(b); a, b = (to_lab(smooth(i, max(h, w) * BLUR)) for i in (a, b)); d = b - a; e = np.linalg.norm(d, axis=2)
    L, n = lumps(opened(e > GAP)); total = np.bincount(L.ravel(), e.ravel(), n + 1); total[0] = 0; names = {r['id']: r['name'] for r in rows}; out = []
    for k in np.argsort(-total, kind='stable')[:min(most, n)]:
        z = L == k; ys, xs = np.nonzero(z); ids, c = np.unique(A[z], return_counts=True); p, q = (np.median(i[z], 0) for i in raw); light, red, yellow = map(float, d[z].mean(0))
        out.append(dict(rank=len(out) + 1, near=names[ids[c.argmax()]], box=[int(xs.min() * f), int(ys.min() * f), int(min((xs.max() + 1) * f, ref.shape[1])), int(min((ys.max() + 1) * f, ref.shape[0]))], area=float(z.mean()), gap=float(e[z].mean()), ref=word(p), now=word(q), light=light, red=red, yellow=yellow, id=int(k)))
    return out, e, L


def words(s):
    """何が違うかを、言葉にする。色の呼び名が変わるほど差が大きければ、部品がないか、ずれている"""
    if s['ref'] != s['now'] and s['gap'] >= OTHER: return f"見本は{s['ref']}、いまは{s['now']}"
    return '、'.join(f'{plus if s[k] > 0 else minus}（{s[k]:+.1f}）' for k, plus, minus in (('light', '明るすぎる', '暗すぎる'), ('red', '赤みが強い', '赤みが足りない'), ('yellow', '黄みが強い', '黄みが足りない')) if abs(s[k]) >= 1.5)


def where(s): x0, y0, x1, y1 = s['box']; return f"{s['near']}のあたり（横{x0}〜{x1}、縦{y0}〜{y1}）"
