#!/usr/bin/env python3
"""見本を100点として、いまの絵に、場所ごとの点をつける。

  python3 score.py 見本.png いまの絵.png                                  絵全体を、自動で場所に分けて測る
  python3 score.py 見本.png 正面.png  見本の横.png 横.png  --note 耳を前へ開いた
  python3 score.py 範囲.json いまの絵.png                                 自分で囲んだ場所だけを測る
  python3 score.py 見本.png いまの絵.png --align                          絵全体の位置と大きさのずれを直してから測る
  python3 score.py 見本.png いまの絵.png --file キャラ.blend               いちばん良い版の絵とファイルを、result/best/ に残す
  python3 score.py --back --file キャラ.blend                             そのファイルを、いちばん良い版へ戻す
  python3 score.py 見本.png いまの絵.png --depth                          AIに奥行きを推定させて、出すぎ・引っこみすぎも探す

範囲のファイル（.json）は、view/pick.html で作る。見本の絵は、範囲のファイルと同じフォルダに置く。
結果は result/ に出る。index.html = 見る物、scores.json = 点、over/ = 重ねた図、history.json = これまでの点、best/ = いちばん良い版"""
import argparse
import hashlib
import json
import os
import re
import shlex
import sys
import tempfile
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageOps

from refscore import align as A
from refscore import depth as D
from refscore import keep as K
from refscore import measure as M
from refscore import report as R
from refscore import spots as S
from refscore import whole as W


def picture(path):
    """スマホの写真は、画面と同じ向きに回す。16ビットの灰色は、8ビットにする。透明な所は、白にする"""
    try: im = ImageOps.exif_transpose(Image.open(path)); im = (Image.fromarray((np.asarray(im) / 257).round().astype('u1')) if im.mode.startswith('I;16') else im).convert('RGBA')
    except OSError as e: raise SystemExit(f'絵として読めない: {path}（{e}）')
    return Image.alpha_composite(Image.new('RGBA', im.size, 'white'), im).convert('RGB')


def load(path, size=None):
    """絵を sRGB の 0〜1 で読む。size があれば、見本の大きさにそろえる"""
    im = picture(path)
    if size and im.size != size:
        if abs(im.width / im.height / (size[0] / size[1]) - 1) > .01: raise SystemExit(f'縦横の比が、見本と違う: 見本 {size[0]}×{size[1]}、{path} {im.width}×{im.height}')
        im = im.resize(size, Image.LANCZOS)
    return np.asarray(im, float) / 255


def areas(spec):
    """範囲のファイルを読む。返すのは、見本の絵の場所と、中身。人からもらった物でも困らないように、形を確かめる"""
    try:
        d = json.loads(spec.read_text('utf-8')); hexes = lambda q: all(re.fullmatch('#[0-9a-fA-F]{6}', c) for c in q)
        ok = d['areas'] and all(len(a['points']) > 2 and all(len(p) == 2 and np.isfinite(p).all() for p in a['points']) and isinstance(a['name'], str) and hexes(a.get('part') or []) and hexes(a.get('other') or []) and 0 < a.get('blur', 6) <= 50 for a in d['areas']) and isinstance(d['ref'], str) and type(d.get('pass', 90)) in (int, float) and 0 <= d.get('pass', 90) <= 100
    except (ValueError, KeyError, TypeError, AttributeError): ok = False
    if not ok: raise SystemExit(f'範囲のファイルとして読めない: {spec}（形は README の「AIに渡して使う」）')
    for a in d['areas']:
        if a.get('part') and not a.get('other'): raise SystemExit(f"「{a['name']}」に、部品でない色（other）がない: {spec}")
    if len({a['name'] for a in d['areas']}) < len(d['areas']): raise SystemExit(f'範囲の名前が重なっている: {spec}。1つずつ、違う名前にする')
    if Path(d['ref']).name != d['ref'] or not (spec.parent / d['ref']).exists(): raise SystemExit(f"見本の絵がない: {d['ref']}（範囲のファイルと同じフォルダに置き、ref には名前だけを書く）")
    return spec.parent / d['ref'], d


def titles(specs):
    """向きの名前。ファイルの名前にし、同じ名前があれば、フォルダの名前も付ける"""
    q = [Path(s) for s in specs]; base = [(p.stem, p.suffix.lower() == '.json') for p in q]; name = [p.stem if base.count(b) == 1 else f'{p.resolve().parent.name}_{p.stem}' for p, b in zip(q, base)]
    if len({(n, b[1]) for n, b in zip(name, base)}) < len(q): raise SystemExit('見本のファイルの名前が重なっている。向きごとに、違う名前にする')
    return name


def put(path, text): f, new = tempfile.mkstemp(dir=path.parent, prefix='.'); os.close(f); Path(new).write_text(text, 'utf-8'); os.chmod(new, 0o644); os.replace(new, path)      # 書いている途中で止まっても、前の物がこわれない


def shelf(out):
    """結果のフォルダを用意して、これまでの点を返す。この道具の物ではないフォルダには、書かない"""
    log, sign = out / 'history.json', out / '.reference-score'      # sign は、この道具が用意したフォルダの印。1回目が途中で止まっても、次から使えるように
    if log.exists():
        try: past = json.loads(log.read_text('utf-8')); ok = isinstance(past, list) and past and all({'time', 'judge', 'rows'} <= set(h) for h in past)
        except (ValueError, TypeError): ok = False
        if not ok: raise SystemExit(f'{log} を、これまでの点として読めない。別の --out を使う')
        return past
    if not sign.exists() and out.exists() and (not out.is_dir() or any(not p.name.startswith('.') for p in out.iterdir())): raise SystemExit(f'{out} に、この道具の物ではない物が入っている。空のフォルダか、新しい名前を --out で渡す')
    out.mkdir(parents=True, exist_ok=True); sign.touch(); return []


def rounded(r): return {k: round(v, 5 if k == 'area' else 1) if isinstance(v, float) else v for k, v in r.items() if k not in ('id', 'spot')}


def lay(src, shot, align, seen):
    """見本と、いまの絵を読む。絵全体のずれを測って seen に残し、align なら、いまの絵のほうを直す"""
    a = picture(src); b = picture(shot); now = None if align else load(shot, a.size); key = (str(src), str(shot))
    if key not in seen: seen[key] = A.find(a, b)
    if align: d = seen[key]; now = np.asarray(A.frame(b, a.size, d['scale'], d['x'], d['y']), float) / 255
    return np.asarray(a, float) / 255, now


def run(pairs, align=False, seen=None, depth=False):
    """[(見本の絵か範囲のファイル, いまの絵), ...] を測る。返すのは、点の一覧、重ねた図、向きごとの点の地図、向きごとの差の大きい所。seen には、絵全体のずれが入る"""
    rows, pics, maps, gaps = [], [], {}, {}; seen = {} if seen is None else seen; tail = '-位置合わせ' if align else ''      # 位置を合わせた点は、合わせていない点とは比べない
    for title, (spec, shot) in zip(titles([p[0] for p in pairs]), pairs):
        spec = Path(spec)
        if spec.suffix.lower() != '.json':
            ref, now = lay(spec, shot, align, seen); got, A, B, f = W.measure(ref, now); ruler = hashlib.sha256(spec.read_bytes()).hexdigest()[:12] + '-全体2' + tail; maps[title] = R.chart(ref, now, A, B, f, got); q, e, L = S.find(ref, now, A, got); gaps[title] = dict(list=[{k: v for k, v in s.items() if k != 'id'} for s in q], pic=R.heat(ref, now, e, q, f))
            if depth: q, e, far = D.compare(*D.guess(ref, now), A, B, f, got); gaps[title]['depth'] = dict(list=q, mean=None if far is None else round(far, 1), pic=R.relief(ref, now, e, q))
            for r in got: rows.append(dict(view=title, whole=True, **rounded(r), advice=M.advice(r), ruler=ruler, goal=90)); pics.append(R.triple(ref, now, R.place(A, B, f, r['id'], ref.shape), most=1100))
            continue
        src, d = areas(spec); ref, now = lay(src, shot, align, seen); sha = hashlib.sha256(src.read_bytes()).hexdigest()
        for a in d['areas']:
            xs, ys = zip(*a['points'])
            if max(xs) <= 0 or max(ys) <= 0 or min(xs) >= ref.shape[1] or min(ys) >= ref.shape[0]: raise SystemExit(f"「{a['name']}」の範囲が、見本の絵（{ref.shape[1]}×{ref.shape[0]}）の外にある: {spec}")
            r, mark = M.measure(ref, now, a)
            ruler = hashlib.sha256(json.dumps([sha, a['points'], a.get('part'), a.get('other'), a.get('blur', 6)]).encode()).hexdigest()[:12] + tail      # 物さしの印。範囲や色を変えたら、前の点とは比べない
            rows.append(dict(view=title + '（囲んだ場所）', whole=False, name=a['name'], **rounded(r), advice=M.advice(r), ruler=ruler, goal=d.get('pass', 90)))
            pics.append(R.triple(ref, now, mark))
    return rows, pics, maps, gaps


near = lambda p: os.path.relpath(p) if Path(p).is_relative_to(Path.cwd()) else p      # 作業フォルダの中なら、短く書く


def shell_quote(arg):
    if os.name == 'nt':
        return "'" + arg.replace("'", "''") + "'"
    return shlex.quote(arg)


ME = ('& ' if os.name == 'nt' else '') + ' '.join(
    shell_quote(near(p)) for p in (sys.executable, os.path.abspath(__file__))
)


def talk(v, best, a):
    """判定と、次にすることを、言葉にする"""
    name = f"（{best['time'][5:16]}{' ' + best['note'] if best['note'] else ''}）" if best else ''
    here = {Path(f).resolve().parent for f in a.file}; mine = best and best['files'] and all(Path(k['path']).parent in here for k in best['files'])      # フォルダごと写した後は、記録の場所が、写す前のフォルダを指している。そこは触らせない
    head = {'最初': 'この版を、いちばん良い版として残した', '採用': '良くなった。この版を、いちばん良い版として残した', '横ばい': 'はっきりした変化はない。いちばん良い版は、そのまま', '不合格': f'悪くなった。いちばん良い版{name}へ戻してから、別の直し方にする' + (f'（{ME} --back ' + ' '.join('--file ' + shell_quote(near(k['path'])) for k in best['files']) + f" --box {shell_quote(v['box'])}" + (f' --out {shell_quote(a.out)}' if a.out != 'result' else '') + '）' if mine else ''), '保留': '判定していない'}[v['state']]
    hand = [f"  戻し方: 残した時とファイルの場所が違うか、--file がない。{Path(a.out) / 'best' / v['box'] / 'files'} の中の物を、自分でコピーして使う"] if v['state'] == '不合格' and best and best['files'] and not mine else []
    return [f"判定: {v['state']}。{head}"] + hand + [f'  理由: {w}' for w in v['why']] + [f'  下がった場所: {w}' for w in v['down'][:3]] + ([f"止める: {v['stop']}。いちばん良い版{name}を見せて、進め方を人に確かめる"] if v['stop'] else [])


def main(argv=None, *, seen=None, keep_identical=False, check_goal=True, verbose=True):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('pairs', nargs='*', metavar='見本 いまの絵'); p.add_argument('--out', default='result', help='結果を置くフォルダ'); p.add_argument('--note', default='', help='何を直したか。これまでの点といっしょに残る')
    p.add_argument('--align', action='store_true', help='絵全体の位置と大きさのずれを直してから測る。カメラを直せない時だけ使う')
    p.add_argument('--file', action='append', default=[], metavar='ファイル', help='いまの絵を作ったファイル（フォルダは渡せない）。良い版の絵といっしょに残し、--back で戻す。何度でも書ける'); p.add_argument('--back', action='store_true', help='--file で渡したファイルを、いちばん良い版へ戻す'); p.add_argument('--box', metavar='名前', help='--back で、どの良い版へ戻すか（result/best/ の中のフォルダの名前。省くと、いちばん新しく残した物）')
    p.add_argument('--goal', type=int, default=90, help='全体の点の目標（はじめは90）'); p.add_argument('--limit', type=int, default=30, help='最初の版から測る回数の上限（はじめは30）'); p.add_argument('--patience', type=int, default=5, help='いちばん良い版を、何回続けて超えなかったら止めるか（はじめは5）')
    p.add_argument('--depth', action='store_true', help='奥行きの検査もする（requirements-depth.txt の部品が要る）')
    p.add_argument('--strict', action='store_true', help='合格に届かない場所があれば、終了コードを 1 にする'); a = p.parse_args(argv)
    if a.back:
        best, done, kept = K.back(a.out, a.file, a.box); print(f"いちばん良い版（{best['time']}{' ' + best['note'] if best['note'] else ''}）へ戻した:"); print('\n'.join('  ' + d for d in done)); print(f'戻す前のファイル: {kept}'); return
    if not a.pairs or len(a.pairs) % 2: p.error('「見本の絵（か範囲のファイル）」と「いまの絵」を、組にして渡す')
    for f in a.file:
        if not Path(f).is_file(): p.error(f'--file には、存在するファイルを渡す（フォルダは渡せない）: {f}')
    if a.depth and all(s.lower().endswith('.json') for s in a.pairs[::2]): p.error('--depth は、範囲のファイルではなく、見本の絵を渡した時に使える')
    out = Path(a.out); past = shelf(out); seen = {} if seen is None else seen; rows, pics, maps, gaps = run(list(zip(a.pairs[::2], a.pairs[1::2])), a.align, seen, a.depth)
    for r in rows:      # 同じ物さしで測った、いちばん新しい点
        r['before'] = next(({k: q[k] for k in ('shape', 'color')} for h in reversed(past) for q in h['rows'] if (q['view'], q['name'], q['ruler']) == (r['view'], r['name'], r['ruler'])), None)
    shifts = [dict(now=Path(k[1]).name, fixed=a.align, **d) for k, d in seen.items()]      # 絵全体のずれ
    slim = [{k: r[k] for k in ('view', 'whole', 'name', 'area', 'shape', 'color', 'ruler', 'plain') if k in r} for r in rows]; verdict = K.settle(out, slim, a.pairs[1::2], a.file, a.note, any(s['off'] and not a.align for s in shifts), keep_identical=keep_identical)
    past.append(dict(time=time.strftime('%Y-%m-%d %H:%M:%S'), note=a.note, judge=verdict['state'], box=verdict['box'], shifts=shifts, rows=slim)); verdict['stop'] = K.stop(past, rows, a.goal, a.limit, a.patience, check_goal=check_goal)
    if (verdict['stop'] or '').startswith('目標') and any(g.get('depth', {}).get('list') for g in gaps.values()): verdict['stop'] += '。ただし、奥行きの違う所が残っている'
    put(out / 'history.json', json.dumps(past, ensure_ascii=False, indent=1)); put(out / 'scores.json', json.dumps(dict(note=a.note, judge=verdict, shifts=shifts, depth={k: dict(mean=g['depth']['mean'], list=[dict(s, area=round(s['area'], 5), what=D.words(s)) for s in g['depth']['list']]) for k, g in gaps.items() if 'depth' in g}, spots={k: [dict(s, area=round(s['area'], 5), **{n: round(s[n], 1) for n in ('gap', 'light', 'red', 'yellow')}, what=S.words(s)) for s in g['list']] for k, g in gaps.items()}, rows=rows), ensure_ascii=False, indent=1))
    says = talk(verdict, K.read(out, verdict['box']), a); R.write(out, rows, pics, maps, gaps, a.note, past, says); ok = lambda r: round(M.points(r) or 0) >= r['goal']; view = None
    if not verbose:
        return 1 if a.strict and not all(map(ok, rows)) else 0
    for r in sorted(rows, key=lambda r: (r['view'], M.points(r) or 0)):
        if r['view'] != view: view = r['view']; print(f'\n{view}' + (f'  全体 {R.total(rows, view)}' if view in maps else ''))
        word = [f"{n} {R.change(r, k)}" for k, n in (('shape', '形'), ('color', '色')) if r[k] is not None]
        print(f"  {'合格' if ok(r) else '　　'} {r['name']}  {'  '.join(word)}" + (f"\n        {'、'.join(r['advice'])}" if r['advice'] else ''))
    for v, g in gaps.items():
        if g['list']: print(f'\n{v}  見本との色の差が大きい所（大きい順。点には数えない）')
        for s in g['list'][:5]: print(f"  {s['rank']} {S.where(s)}  {S.words(s)}")
        if 'depth' in g: print(f"\n{v}  奥行き（AIの推定。点には数えない）" + '  ' + D.summary(g['depth']))
        for s in g.get('depth', {}).get('list', []): print(f"  {s['name']}  {D.words(s)}")
    print(f"\n{sum(map(ok, rows))} / {len(rows)} か所が合格。見る物: {out / 'index.html'}")
    for s in shifts:
        if a.align: print(f"位置合わせ: {s['now']} は、見本から {A.words(s)} だった。直してから測った")
        elif s['off']: print(f"\n注意: {s['now']} は、絵全体が見本からずれている（{A.words(s)}）。位置のずれのせいで、点が低く出ていることがある。\n      部品を直す前に、カメラを直して描き直す（README の「位置のずれを直す」）。描き直せない絵なら --align を付けて測る。")
    print('\n' + '\n'.join(says))
    return 1 if a.strict and not all(map(ok, rows)) else 0


if __name__ == '__main__': sys.exit(main())
