"""重ねた図と、結果のページ（絵も入った HTML 1 枚）を作る"""
import base64
import io
import json
import re
from html import escape
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from refscore import depth as D
from refscore import spots as S
from refscore.measure import points
from refscore.whole import mean

BOTH, REF, NOW = (63, 157, 74), (220, 59, 52), (36, 117, 216)      # 重なり、見本だけ、いまだけ（view/pick.css と同じ）

CSS = """:root{--ink:#161616;--soft:#5c5c5c;--line:#cfcfcf}*{box-sizing:border-box;min-width:0}
body{margin:0;background:#e6e6e6;color:var(--ink);font:16px/1.6 system-ui,-apple-system,"Hiragino Sans","Yu Gothic UI","Noto Sans JP",sans-serif}
main{max-width:1240px;margin:auto;padding:clamp(20px,4vw,48px) max(4vw,16px)}h1{font-size:clamp(28px,4vw,40px);line-height:1.2;margin:0}
.key{margin:10px 0 0;color:var(--soft)}.key i{display:inline-block;width:12px;height:12px;border-radius:2px;margin:0 6px 0 16px;vertical-align:-1px}
h2{font-size:22px;margin:44px 0 0}article{display:grid;grid-template-columns:minmax(220px,300px) minmax(0,1fr);gap:24px;padding:22px 0;border-top:1px solid var(--line);margin-top:14px}
h3{font-size:19px;margin:0 0 10px;overflow-wrap:anywhere}.pt{display:grid;grid-template-columns:2em auto 1fr;gap:10px;align-items:baseline;margin:0 0 4px}.pt b{font-size:34px;line-height:1.1;font-variant-numeric:tabular-nums}.pt s{text-decoration:none;color:var(--soft);font-variant-numeric:tabular-nums}
.bar{height:6px;background:#cdcdcd;position:relative;margin:0 0 14px}.bar i{position:absolute;inset:0 auto 0 0;background:var(--soft)}.ok .bar.hit i,.bar.hit i{background:#3f9d4a}.bar:after{content:"";position:absolute;top:-2px;bottom:-2px;width:2px;background:var(--ink);left:var(--goal)}
.tip{margin:0;font-size:15px}.all{margin:6px 0 12px}.all b{font-size:34px;line-height:1.1;margin-left:8px;font-variant-numeric:tabular-nums}figure{margin:0}figure img{display:block;width:100%;height:auto;max-height:78vh;object-fit:contain;object-position:left top}figcaption{display:grid;grid-template-columns:repeat(3,1fr);font-size:14px;color:var(--soft)}
.judge{margin:8px 0 0;white-space:pre-wrap}.judge:first-of-type{font-weight:700;font-size:19px}.gap{margin:28px 0 10px}.gaps{margin:12px 0 0;padding-left:1.8em;font-size:15px}table{border-collapse:collapse;margin-top:14px;font-variant-numeric:tabular-nums}.wide{overflow-x:auto}td,th{padding:6px 18px 6px 0;text-align:left;border-bottom:1px solid var(--line);white-space:nowrap;font-weight:400}th{color:var(--soft);font-size:14px}
@media(max-width:760px){article{grid-template-columns:minmax(0,1fr)}}"""


def triple(ref, now, mark, gap=8, most=1500):
    """見本・いま・重ねた図を、範囲のまわりだけ切り出して、横に並べる"""
    x0, y0, x1, y1 = mark['box']; a, b = ((i[y0:y1, x0:x1] * 255).round().astype('u1') for i in (ref, now)); m = (a * .35 + 160).astype('u1'); A, B, z = mark['ref'], mark['now'], mark['area']
    if not mark['whole']: m[A & B], m[A & ~B], m[B & ~A] = BOTH, REF, NOW      # 色だけを測る場所は、塗らない
    p = np.pad(z, 1); edge = z & ~(p[:-2, 1:-1] & p[2:, 1:-1] & p[1:-1, :-2] & p[1:-1, 2:]); m[edge] = 30      # 囲んだ線
    s = np.full((a.shape[0], gap, 3), 230, 'u1'); im = Image.fromarray(np.hstack([a, s, b, s, m])); k = min(most / im.width, 3)
    return im.resize((round(im.width * k), round(im.height * k)), Image.LANCZOS)


def place(A, B, f, g, size):
    """自動で分けた場所 g の印を、元の大きさに広げて、まわりだけ切り出す"""
    H, W = size[:2]; ys, xs = np.nonzero((A == g) | (B == g)); y0, x0 = max(ys.min() - 8, 0), max(xs.min() - 8, 0); y1, x1 = min(ys.max() + 9, A.shape[0]), min(xs.max() + 9, A.shape[1]); box = (x0 * f, y0 * f, min(x1 * f, W), min(y1 * f, H))
    a, b = ((i[y0:y1, x0:x1] == g).repeat(f, 0).repeat(f, 1)[:box[3] - box[1], :box[2] - box[0]] for i in (A, B)); return dict(box=box, ref=a, now=b, area=np.zeros_like(a), whole=False)


def chart(ref, now, A, B, f, rows, goal=90, most=1500):
    """点の地図。見本、いま、場所ごとの点を書いた絵を、横に並べる。緑は合格、赤は点が低いほど濃い"""
    H, W = ref.shape[:2]; L = B.repeat(f, 0).repeat(f, 1)[:H, :W]; m = now.mean(2, keepdims=True).repeat(3, 2) * 110 + 135
    for r in rows: p = round(points(r)); z = L == r['id']; k = .35 if p >= goal else .12 + .78 * ((goal - p) / goal) ** .6; m[z] = m[z] * (1 - k) + np.array(BOTH if p >= goal else REF) * k
    e = np.zeros(L.shape, bool); e[:, 1:] |= L[:, 1:] != L[:, :-1]; e[1:] |= L[1:] != L[:-1]; m[e] = 255
    s = np.full((H, max(W // 80, 4), 3), 230, 'u1'); im = Image.fromarray(np.hstack([(ref * 255).round().astype('u1'), s, (now * 255).round().astype('u1'), s, m.astype('u1')])); k = most / im.width; im = im.resize((most, round(im.height * k)), Image.LANCZOS)
    d, font, done = ImageDraw.Draw(im), ImageFont.load_default(17), []
    for r in sorted(rows, key=points):      # 点の低い所から書く。重なる数字は、書かない
        x, y = ((v * f + f / 2 + o) * k for v, o in zip(r['spot'], (2 * (W + s.shape[1]), 0)))
        if all(abs(x - u) > 27 or abs(y - v) > 19 for u, v in done): done.append((x, y)); d.text((x, y), f'{points(r):.0f}', font=font, fill='white', stroke_width=3, stroke_fill=(20, 20, 20), anchor='mm')
    return im


def heat(ref, now, e, spots, f, most=1500):
    """差の図。見本、いま、色の差の濃さと順番を、横に並べる"""
    H, W = ref.shape[:2]; g = np.clip(e / 40, 0, 1)[..., None] ** .7; g = g.repeat(f, 0).repeat(f, 1)[:H, :W]; m = now.mean(2, keepdims=True).repeat(3, 2) * 110 + 135; m = m * (1 - g) + np.array(REF) * g
    s = np.full((H, max(W // 80, 4), 3), 230, 'u1'); im = Image.fromarray(np.hstack([(ref * 255).round().astype('u1'), s, (now * 255).round().astype('u1'), s, m.astype('u1')])); k = most / im.width; im = im.resize((most, round(im.height * k)), Image.LANCZOS); d, font = ImageDraw.Draw(im), ImageFont.load_default(17)
    for q in reversed(spots):
        for side in (0, 1, 2): o = side * (W + s.shape[1]); d.rectangle([(v + (0 if i % 2 else o)) * k for i, v in enumerate(q['box'])], outline=NOW, width=2)
        x, y = (q['box'][0] + 2 * (W + s.shape[1])) * k, q['box'][1] * k; d.text((x + 3, max(y - 9, 9)), str(q['rank']), font=font, fill='white', stroke_width=3, stroke_fill=NOW, anchor='lm')
    return im


def relief(ref, now, e, places, most=1500):
    """奥行きの図。見本、いま、差（赤は手前に出ている、青は奥へ引っこんでいる）を、横に並べる"""
    H, W = ref.shape[:2]; g = (np.clip(np.abs(e) / 25, 0, 1) ** .7)[..., None]; m = now.mean(2, keepdims=True).repeat(3, 2) * 110 + 135; m = m * (1 - g) + np.where(e[..., None] > 0, np.array(REF), np.array(NOW)) * g
    s = np.full((H, max(W // 80, 4), 3), 230, 'u1'); im = Image.fromarray(np.hstack([(ref * 255).round().astype('u1'), s, (now * 255).round().astype('u1'), s, m.astype('u1')])); k = most / im.width; im = im.resize((most, round(im.height * k)), Image.LANCZOS); d, font = ImageDraw.Draw(im), ImageFont.load_default(17)
    for q in places: x = ((q['box'][0] + q['box'][2]) / 2 + 2 * (W + s.shape[1])) * k; y = (q['box'][1] + q['box'][3]) / 2 * k; d.text((x, y), f"{q['gap']:+.0f}%", font=font, fill='white', stroke_width=3, stroke_fill=(20, 20, 20), anchor='mm')
    return im


def total(rows, view):
    q = [r for r in rows if r['view'] == view and r['whole']]; now = mean(q); old = mean([dict(r, **r['before']) for r in q]) if all(r.get('before') for r in q) else None
    return f'{old:.0f} → {now:.0f}点' if old is not None and round(old) != round(now) else f'{now:.0f}点'


def change(r, k):
    """「48 → 90」の形。前の点がなければ、いまの点だけ"""
    old = (r.get('before') or {}).get(k); return f'{old:.0f} → {r[k]:.0f}点' if old is not None and round(old) != round(r[k]) else f'{r[k]:.0f}点'


def write(out, rows, pics, maps, gaps, note, past, says=()):
    over = out / 'over'; over.mkdir(exist_ok=True); body, view = [], None
    log, made = over / 'list.json', []
    try: old = json.loads(log.read_text('utf-8'))
    except (OSError, ValueError): old = []
    for n in old if isinstance(old, list) else []:      # 消すのは、前の回にこの道具が書いた絵だけ
        if isinstance(n, str) and Path(n).name == n and n.endswith('.jpg'): (over / n).unlink(missing_ok=True)

    def save(pic, name):
        buf = io.BytesIO(); pic.save(buf, 'JPEG', quality=88); n = re.sub(r'[^\w-]+', '_', name); made.append(n + (f'_{len(made)}' if n + '.jpg' in made else '') + '.jpg'); (over / made[-1]).write_bytes(buf.getvalue()); return 'data:image/jpeg;base64,' + base64.b64encode(buf.getvalue()).decode()

    for r, pic in sorted(zip(rows, pics), key=lambda q: (q[0]['view'], points(q[0]) or 0)):
        if r['view'] != view:
            view = r['view']; body.append(f'<h2>{escape(view)}</h2>')
            if view in maps: body.append(f'<p class="all">全体 <b>{total(rows, view)}</b></p><figure><img src="{save(maps[view], view + "_全体")}" alt="見本、いま、点の地図"><figcaption><span>見本</span><span>いま</span><span>点の地図（緑は合格、赤は低いほど濃い）</span></figcaption></figure>')
            if view in gaps and gaps[view]['list']: body.append(f'<h3 class="gap">見本との色の差が大きい所</h3><figure><img src="{save(gaps[view]["pic"], view + "_差")}" alt="見本、いま、差の図"><figcaption><span>見本</span><span>いま</span><span>差の図（赤いほど、差が大きい）</span></figcaption></figure><ol class="gaps">' + ''.join(f'<li>{escape(S.where(s))}：{escape(S.words(s))}</li>' for s in gaps[view]['list']) + '</ol>')
            if 'depth' in gaps.get(view, {}): d = gaps[view]['depth']; body.append(f'<h3 class="gap">奥行き（AIの推定。点には数えない）</h3><figure><img src="{save(d["pic"], view + "_奥行き")}" alt="見本、いま、奥行きの差"><figcaption><span>見本</span><span>いま</span><span>赤は手前に出ている、青は奥へ引っこんでいる</span></figcaption></figure><ol class="gaps">' + (''.join(f'<li>{escape(s["name"])}：{escape(D.words(s))}</li>' for s in d['list']) or f'<li>{D.summary(d)}</li>') + '</ol>')
        src = save(pic, f"{r['view']}_{r['name']}"); pts = ''
        for k, n in (('shape', '形'), ('color', '色')):
            if r[k] is None: continue
            old = (r.get('before') or {}).get(k); hit = ' hit' if round(r[k]) >= r['goal'] else ''
            pts += f'<p class="pt">{n}<b>{r[k]:.0f}</b><s>{"" if old is None else f"前は {old:.0f}"}</s></p><div class="bar{hit}" style="--goal:{r["goal"]}%"><i style="width:{r[k]}%"></i></div>'
        body.append(f'<article><div><h3>{escape(r["name"])}</h3>{pts}<p class="tip">{escape("、".join(r["advice"]))}</p></div><figure><img src="{src}" alt="見本、いま、重ねた図"><figcaption><span>見本</span><span>いま</span><span>重ねた図</span></figcaption></figure></article>')
    ok = sum(round(points(r) or 0) >= r['goal'] for r in rows); names = list(dict.fromkeys((r['view'], None if r['whole'] else r['name']) for r in rows)); table = ''      # 自動で分けた場所は、向きごとに1つの点にまとめる
    if len(past) > 1:
        def cell(h, n):
            q = [q for q in h['rows'] if q['view'] == n[0] and q['whole'] and q['ruler'] == ruler.get(n[0])]
            return one(h, n) if n[1] else f'{mean(q):.0f}' if q else ''
        ruler = {r['view'] if r['whole'] else (r['view'], r['name']): r['ruler'] for r in rows}; one = lambda h, n: next((' / '.join('—' if q[k] is None else f'{q[k]:.0f}' for k in ('shape', 'color')) for q in h['rows'] if (q['view'], q['name']) == n and q['ruler'] == ruler.get(n)), '')
        table = '<h2>これまでの点（囲んだ場所は、形 / 色）</h2><div class="wide"><table><tr><th>時刻</th>' + ''.join(f'<th>{escape(b or a + " 全体")}</th>' for a, b in names) + '<th>判定</th><th>直したこと</th></tr>' + ''.join(f'<tr><td>{escape(str(h["time"])[5:16])}</td>' + ''.join(f'<td>{cell(h, n)}</td>' for n in names) + f'<td>{escape(str(h.get("judge", "")))}</td><td>{escape(h["note"])}</td></tr>' for h in past[-20:]) + '</table></div>'
    key = ''.join(f'<i style="background:rgb{c}"></i>{n}' for c, n in ((BOTH, '重なり'), (REF, '見本だけ'), (NOW, 'いまだけ')))
    log.write_text(json.dumps(made, ensure_ascii=False), 'utf-8'); (out / 'index.html').write_text(f'<!DOCTYPE html><html lang="ja"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>{ok}／{len(rows)}か所が合格</title><style>{CSS}</style><main><h1>{len(rows)}か所のうち、{ok}か所が合格</h1>{"".join(f"<p class=judge>{escape(s)}</p>" for s in says)}<p class="key">{escape(note)}{key}</p>{"".join(body)}{table}</main></html>', 'utf-8')
