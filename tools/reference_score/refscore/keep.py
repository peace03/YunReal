"""直す前の、いちばん良い版と比べて、採用か不合格かを決める。いちばん良い版を残し、戻せるようにし、いつ止めるかを知らせる

不合格にするのは、向きごとの全体の点か、自分で囲んだ場所の点が下がった時だけ。自動で分けた場所は、1か所を直すと
まわりも動くので、下がっても知らせるだけにする（作者の版の並びでは、1か所の5点の下がりで不合格にすると、良くなった版まで、ほとんど全部はじいた）"""
import hashlib
import json
import os
import re
import shlex
import shutil
import tempfile
import time
from pathlib import Path

from refscore.measure import points
from refscore.whole import mean

ALL = 1             # 向きごとの全体の点が、これだけ下がったら不合格、上がったら採用。無害な変化（圧縮、ざらつき、1画素のずれ）では、0.8点までしか動かなかった
ONE = 5             # 場所の点が、これだけ動いたら、本当に変わったとみなす。無害な変化では、3.8点までしか動かなかった

mark = lambda rows: {(r['view'], r['name'], r['ruler']) for r in rows}
views = lambda rows: list(dict.fromkeys(r['view'] for r in rows))


def judge(rows, best):
    """返すのは、判定と、その理由と、下がった場所。best は、いちばん良い版の点の一覧"""
    old = {(r['view'], r['name']): r for r in best}; pair = [(r, points(old[r['view'], r['name']]), points(r)) for r in rows]; pair = [(r, a, b) for r, a, b in pair if a is not None and b is not None]; bad, good, sums = [], [], []
    for v in views(rows):
        q = [r for r in rows if r['view'] == v]
        if not q[0]['whole']: continue
        a, b = mean([r for r in best if r['view'] == v]), mean(q); sums.append(b - a)
        if b - a <= -ALL: bad.append(f'{v}の全体 {a:.1f} → {b:.1f}点')
        if b - a >= ALL: good.append(f'{v}の全体 {a:.1f} → {b:.1f}点')
    down = sorted(((b - a, r, f"{r['view']}の{r['name']} {a:.0f} → {b:.0f}点") for r, a, b in pair if b - a <= -ONE and not r.get('plain')), key=lambda q: q[0]); up = [f"{r['view']}の{r['name']} {a:.0f} → {b:.0f}点" for r, a, b in sorted(pair, key=lambda q: q[1] - q[2]) if b - a >= ONE and not r.get('plain')]
    bad += [w for _, r, w in down if not r['whole']]; down = [w for _, r, w in down if r['whole']]
    if bad: return '不合格', bad, down
    if good or up and sum(sums) >= 0: return '採用', good or up[:3], down
    return '横ばい', [], down


def settle(out, rows, shots, files, note, off, *, keep_identical=False):
    """いまの版を比べて、良くなっていれば out/best/ に残す。良い版は、見本・向き・囲んだ場所の組み合わせごとに、別々に持つ。off は、絵全体の位置がずれているか"""
    files = list(dict.fromkeys(str(Path(f).resolve()) for f in files)); now = mark(rows); old = boxes(out); same = next(((p, b) for p, b in old if mark(b['rows']) == now), None); wide = next((b for _, b in old if mark(b['rows']) > now), None)
    hold = lambda *why: dict(state='保留', why=list(why), down=[], box=same and same[0].name)
    if all(r[k] is None for r in rows for k in ('shape', 'color')): return hold('点が1つも出ていない。範囲と、選んだ色を見直す')
    if not keep_identical and all(r[k] in (None, 100) for r in rows for k in ('shape', 'color')): return hold('見本と同じ絵を測ったので、いちばん良い版としては残さない')
    if off: return hold('絵全体の位置がずれている。先に位置を直す')
    if not same and wide: return hold(f"いちばん良い版より、測った向きや場所が少ない（良い版: {'、'.join(views(wide['rows']))}）。同じ組み合わせで測る")
    box, best = same or (Path(out) / 'best' / (re.sub(r'[^\w-]+', '_', views(rows)[0])[:40] + '-' + hashlib.sha256(repr(sorted(now)).encode()).hexdigest()[:8]), None)
    state, why, down = judge(rows, best['rows']) if best else ('最初', [], [])
    if state == '採用' and len(files) < len(best['files']): return hold(*why, 'ただし、良い版といっしょに残したファイル（' + '、'.join(Path(k['path']).name for k in best['files']) + f'）より、今回 --file で渡された数が少ない（{len(files)}個）。残した物を失わないように、良い版は入れ替えていない。--file を付けて測り直す')
    if state in ('最初', '採用'): save(box, rows, shots, files, note)
    return dict(state=state, why=why, down=down, box=box.name)


def boxes(out): return [(p.parent, json.loads(p.read_text('utf-8'))) for p in sorted((Path(out) / 'best').glob('*/best.json')) if not p.parent.name.startswith('.')]


def read(out, box): return next((b for p, b in boxes(out) if p.name == box), None)


def save(box, rows, shots, files, note):
    if box.exists() and not (box / 'best.json').exists(): raise SystemExit(f'{box} に、この道具の物ではない物が入っている。別の --out を使う')
    box.parent.mkdir(parents=True, exist_ok=True); new = Path(tempfile.mkdtemp(prefix='.new-', dir=box.parent)); kept = {}
    try:
        for kind, q in (('shots', shots), ('files', files)):
            kept[kind] = [dict(path=str(Path(p).resolve()), copy=f'{kind}/{i + 1}_{Path(p).name}') for i, p in enumerate(q)]; (new / kind).mkdir()
            for k in kept[kind]: shutil.copy2(k['path'], new / k['copy'])
        (new / 'best.json').write_text(json.dumps(dict(time=time.strftime('%Y-%m-%d %H:%M:%S'), at=time.time(), note=note, **kept, rows=rows), ensure_ascii=False, indent=1), 'utf-8')
    except OSError as e: shutil.rmtree(new); raise SystemExit(f'いちばん良い版を残せなかった。前の良い版は、そのまま: {e}')
    if not box.exists(): new.rename(box); return
    was = new.with_name(new.name.replace('.new-', '.old-')); past = json.loads((box / 'best.json').read_text('utf-8')); box.rename(was)      # 写し終えてから、入れ替える
    try: new.rename(box)
    except OSError as e: was.rename(box); shutil.rmtree(new); raise SystemExit(f'いちばん良い版を入れ替えられなかった。前の良い版は、そのまま: {e}')
    if not {k['path'] for k in past['files']} <= {k['path'] for k in kept['files']}: past_box = box.parent / '前の版'; past_box.mkdir(exist_ok=True); was.rename(past_box / f"{box.name}-{time.strftime('%Y%m%d-%H%M%S')}{was.name[4:]}"); return      # 今回は渡されていないファイルが入っているので、消さずに残す
    for f in [was / 'best.json'] + [was / kind / Path(k['copy']).name for kind in ('shots', 'files') for k in past[kind]]: f.unlink(missing_ok=True)      # 消すのは、この道具が入れた物だけ
    for d in (was / 'shots', was / 'files', was):
        try: d.rmdir()
        except OSError: pass
    if was.exists(): was.rename(was.with_name('ほかの物-' + was.name[5:]))


def back(out, files, box=None):
    """名前を渡されたファイルだけを、いちばん良い版へ戻す。戻す先は、記録ではなく、渡された名前で決める（記録が書きかえられていても、ほかの場所を触らない）。戻す前のファイルは out/undone/ に残す。box は、良い版が2つ以上ある時の、どれか（省くと、いちばん新しく残した物）"""
    want = [Path(f).resolve() for f in dict.fromkeys(files)]; have = {p.name: (p, b) for p, b in boxes(out) if b['files'] and box in (None, p.name) and {str(w) for w in want} <= {k['path'] for k in b['files']}}
    if not want or not have:
        can = [f"  {b['time']} {b['note']}: " + ' '.join('--file ' + shlex.quote(k['path']) for k in b['files']) for _, b in boxes(out) if b['files']]
        raise SystemExit(('戻すファイルを --file で渡す' if not want else 'そのファイルを残した版がない') + '。何も変えていない。' + ('残してある物（この命令で戻すと、ここに書いた場所のファイルが置きかわる）:\n' + '\n'.join(can) if can else '点をつける時に --file で渡したファイルだけを戻せる'))
    box, best = max(have.values(), key=lambda q: q[1].get('at', 0)); plan = [(box / next(k['copy'] for k in best['files'] if k['path'] == str(w)), w) for w in want]
    for src, w in plan:
        if not src.is_file() or src.resolve().parent != (box / 'files').resolve(): raise SystemExit(f'残したはずのコピーがない: {src}。何も変えていない')
        if w.exists() and not w.is_file(): raise SystemExit(f'ファイルではない物に変わっている: {w}。何も変えていない')
    (Path(out) / 'undone').mkdir(exist_ok=True); keep = Path(tempfile.mkdtemp(prefix=time.strftime('%Y%m%d-%H%M%S-'), dir=Path(out) / 'undone')); ready, done = [], []
    try:
        for i, (src, w) in enumerate(plan):      # 先に全部を写し終えて、いまの物も残してから、入れ替える
            w.parent.mkdir(parents=True, exist_ok=True); tmp = w.with_name(f'.{w.name}.{keep.name}'); ready.append((tmp, w, keep / f'{i + 1}_{w.name}')); shutil.copy2(src, tmp)
            if w.exists(): shutil.copy2(w, ready[-1][2])
        for tmp, w, was in ready: os.replace(tmp, w); done.append((w, was))
    except OSError as e:
        left = []
        for w, was in done:
            try: shutil.copy2(was, w) if was.exists() else w.unlink()
            except OSError: left.append(w.name)
        raise SystemExit(f'戻せなかった: {e}\n' + (f"途中まで変わった物がある（{'、'.join(left)}）。変わる前の物は、ここに残っている: {keep}" if left else 'どのファイルも、元のままにした'))
    finally:
        for tmp, *_ in ready: tmp.unlink(missing_ok=True)
    return best, [str(w) for w in want], keep


def stop(past, rows, goal, limit, patience, *, check_goal=True):
    """止める理由。続けてよければ None。past は、いまの回まで入った、これまでの記録"""
    past = [h for h in past if h.get('box') == past[-1].get('box')]; start = max((i for i, h in enumerate(past) if h.get('judge') == '最初'), default=None)
    if start is None: return None
    run = past[start:]; state = [h.get('judge') for h in run if h.get('judge') != '保留']; idle = len(state) - 1 - max(i for i, s in enumerate(state) if s in ('最初', '採用'))
    if check_goal and run[-1].get('judge') not in ('保留', '不合格') and all(round(mean([r for r in rows if r['view'] == v])) >= goal if whole else all(round(points(r) or 0) >= r['goal'] for r in rows if r['view'] == v) for v, whole in {r['view']: r['whole'] for r in rows}.items()): return f'目標に届いた（全体{goal}点以上）。見本と並べて、目で確かめる'
    if len(run) >= limit: return f'最初の版から{len(run)}回測った（上限は{limit}回）'
    if idle >= patience: return f'{idle}回続けて、いちばん良い版を超えていない。同じ直し方をやめる'
    return None
