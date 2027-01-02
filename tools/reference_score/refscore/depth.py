"""奥行きを AI に推定させて、見本より手前に出すぎた所と、奥へ引っこみすぎた所を探す

YunReal에서는 로컬에 캐시된 Depth Anything V2 Small (Apache-2.0)을 사용한다.
本当の距離ではなく、絵から推定した値。同じ AI に2枚とも見せて、その差だけを見る。点には数えない"""
import numpy as np
from PIL import Image

MODEL, VERSION = 'depth-anything/Depth-Anything-V2-Small-hf', '5426e4f0f36572d16453bbda7a8389317b1bef99'
FAR = .15           # 絵の中のいちばん奥から、これより近くにある物だけを比べる（背景を除く）
SMALL = .001        # 絵全体に対する広さが、これより小さい場所は、比べない
GAP = 8             # 差が、奥行き全体のこの % より大きい場所を知らせる。形が同じ絵では、光や髪の色を変えても4%まで、圧縮やざらつきでも7%までだった


def guess(*pics):
    """絵（0〜1）ごとの、奥行きの推定。大きいほど手前"""
    try:
        import torch
        from transformers import AutoImageProcessor, AutoModelForDepthEstimation
    except ImportError as exc:
        raise SystemExit('깊이 검사 의존성 설치: python -m pip install -r tools/reference_score/requirements-depth.txt') from exc
    options = dict(revision=VERSION, local_files_only=True, token=False)
    try:
        ready = AutoImageProcessor.from_pretrained(MODEL, **options)
        net = AutoModelForDepthEstimation.from_pretrained(MODEL, use_safetensors=True, **options).eval()
    except OSError as exc:
        raise SystemExit(f'로컬 캐시에 {MODEL}@{VERSION} 설정 또는 safetensors 가중치가 없습니다: {exc}') from exc
    out = []
    for a in pics:
        im = Image.fromarray((np.asarray(a) * 255).round().astype('u1'))
        with torch.inference_mode(): d = net(**ready(images=im, return_tensors='pt')).predicted_depth[0].numpy()
        out.append(np.asarray(Image.fromarray(d).resize(im.size, Image.BILINEAR), float))
    return out


def near(d): lo, hi = np.percentile(d, (1, 99)); return (d - lo) / max(hi - lo, 1e-9) > FAR


def compare(a, b, A, B, f, rows, most=5):
    """a は見本、b はいまの、奥行きの推定。A・B・f・rows は whole.measure が返す物。返すのは、差の大きい場所の一覧と、差の絵（%。＋は手前）と、差の平均（測れなかった時は None）"""
    H, W = a.shape; A, B = (i.repeat(f, 0).repeat(f, 1)[:H, :W] for i in (A, B)); m = near(a) & near(b) & (A == B) & ~np.isin(A, [r['id'] for r in rows if r.get('plain')]); D = np.zeros((H, W))      # 輪郭のずれは、形の点で見ているので、重なった所だけを比べる
    if m.sum() < H * W * .01: return [], D, None      # 比べられる広さがない
    x, y = b[m], a[m]; w = np.ones(len(x))
    for _ in range(12):      # 推定した奥行きは、倍率と基準の位置が絵ごとに違うので、そろえてから比べる。大きく違う場所には、引っぱられないようにする
        X, Y = np.average(x, weights=w), np.average(y, weights=w); k = np.average((x - X) * (y - Y), weights=w) / max(np.average((x - X) ** 2, weights=w), 1e-12); e = np.abs(k * (x - X) + Y - y); w = 1 / np.maximum(e / max(1.5 * np.median(e), 1e-9), 1)
    lo, hi = np.percentile(y, (2, 98)); D[m] = (k * (x - X) + Y - y) / max(hi - lo, 1e-9) * 100; out = []
    for r in rows:
        z = m & (A == r['id'])
        if z.sum() < H * W * SMALL: continue
        v = float(D[z].mean())
        if abs(v) >= GAP: ys, xs = np.nonzero(z); out.append(dict(name=r['name'], gap=round(v, 1), box=[int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1], area=float(z.mean())))
    return sorted(out, key=lambda s: -abs(s['gap']) * s['area'] ** .5)[:most], D, float(np.abs(D[m]).mean())


def summary(d): return '' if d['list'] else '測れなかった（2枚で重なる所が少なすぎる）' if d['mean'] is None else '大きな違いは見つからない'


def words(s): return f"見本より{'手前に出ている' if s['gap'] > 0 else '奥へ引っこんでいる'}（奥行き全体の{abs(s['gap']):.0f}%）"
