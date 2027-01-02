// 見本といまの絵を置くと、絵全体に点をつける（計算は whole.js）。細かく見たい場所は、自分で囲む（計算は core.js）
{
  const $ = s => document.querySelector(s), cv = $('#cv'), g = cv.getContext('2d'), list = $('#list');
  const css = getComputedStyle(document.documentElement), RGB = Object.fromEntries(['both', 'ref', 'now'].map(k => [k, [1, 3, 5].map(i => parseInt(css.getPropertyValue(`--${k}`).trim().slice(i, i + 2), 16))]));
  const PASS = 90, S = { ref: null, now: null, areas: [], sel: -1, auto: null, res: null, pick: null, view: 'over', mode: 'look', draft: null, hover: null, redo: null, trial: '', k: 1, x: 0, y: 0, fit: true, past: [], got: [] };
  const sheet = document.createElement('canvas');      // 重ねた図
  const el = (tag, o = {}, ...kids) => { const e = Object.assign(document.createElement(tag), o); e.append(...kids); return e; };
  const area = () => S.areas[S.sel], ready = a => a && a.points.length > 2 && (!a.part.length || a.other.length);
  const say = t => { $('#tip').textContent = t; };

  // ---- 絵を読む
  const picture = async (src, name, like) => {
    const im = new Image(); await new Promise((ok, ng) => { im.onload = ok; im.onerror = ng; im.src = src; });
    const w = like ? like.w : im.naturalWidth, h = like ? like.h : im.naturalHeight;
    if (like && Math.abs(im.naturalWidth / im.naturalHeight / (w / h) - 1) > .01) throw { say: `縦横の比が、見本と違います（見本 ${w}×${h}、いま ${im.naturalWidth}×${im.naturalHeight}）` };
    const c = el('canvas', { width: w, height: h }), t = c.getContext('2d', { willReadFrequently: true });
    t.fillStyle = '#fff'; t.fillRect(0, 0, w, h); t.imageSmoothingQuality = 'high'; t.drawImage(im, 0, 0, w, h);
    return { w, h, name, c, data: t.getImageData(0, 0, w, h).data };
  };
  const busy = t => { say(t); return new Promise(r => setTimeout(r, 30)); };      // 言葉を画面に出してから、重い計算に入る
  const open = async (kind, file) => {
    if (kind === 'now' && (S.trial || !S.ref)) return say('先に、見本の絵を置いてください');
    const url = URL.createObjectURL(file);
    try {
      const p = await picture(url, file.name, kind === 'now' ? S.ref : null); await busy(kind === 'now' ? '点をつけています' : '見本を、場所に分けています');
      if (kind === 'now') { S.now = p; S.res = Whole.measure(S.auto, p); if (S.mode === 'look') S.view = 'over'; say(TIPS[S.mode]); all(); }
      else { if (S.trial) { S.areas = []; S.past = []; S.sel = -1; } Object.assign(S, { ref: p, now: null, res: null, pick: null, trial: '', fit: true, view: 'over', auto: Whole.read(p) }); mode('look'); all(); say('続けて、いまの絵を置くと、点がつきます'); }
    } catch (e) { say(e.say || `「${file.name}」を絵として読めません`); }
    URL.revokeObjectURL(url);
  };
  const only = (name, me, list = S.areas) => { let n = name, i = 2; while (list.some(a => a !== me && a.name === n)) n = `${name}（${i++}）`; return n; };      // 同じ名前の場所を作らない。点は、名前で前の点と比べる
  const openJson = async file => {
    try {
      const d = JSON.parse(await file.text()), hex = q => (q || []).every(c => /^#[0-9a-f]{6}$/i.test(c)), at = p => p.length === 2 && p.every(Number.isFinite), soft = b => Number.isFinite(b) && b > 0 && b <= 50;
      if (!d.areas.length || !d.areas.every(a => a.points.length > 2 && a.points.every(at) && hex(a.part) && hex(a.other) && soft(a.blur ?? 6))) throw 0;      // 人からもらった範囲でも、色と数のほかは受け取らない
      const areas = d.areas.map(a => ({ name: String(a.name), points: a.points, part: a.part || [], other: a.other || [], blur: a.blur ?? 6 }));
      areas.forEach((a, i) => { a.name = only(a.name, a, areas.slice(0, i)); });
      if (S.trial) Object.assign(S, { ref: null, now: null, auto: null, res: null, trial: '' }); else keep();
      S.areas = areas; S.sel = 0; S.pick = null; mode('look'); all(); say(S.ref?.name === d.ref ? '範囲を開きました' : `範囲を開きました。見本の「${d.ref}」を置いてください`);
    } catch { say(`「${file.name}」は、範囲のファイルではありません`); }
  };
  const drop = async fs => { for (const f of fs) await (/json$/.test(f.name) ? openJson(f) : open(S.trial || !S.ref ? 'ref' : 'now', f)); };

  // ---- 直した跡
  const keep = () => { S.past.push(JSON.stringify([S.areas, S.sel])); if (S.past.length > 60) S.past.shift(); };
  const undo = () => { if (S.draft?.length) { S.draft.pop(); return draw(); } const p = S.past.pop(); if (p) { [S.areas, S.sel] = JSON.parse(p); all(); } };

  // ---- 測る
  const measure = i => { S.got[i] = ready(S.areas[i]) ? Core.measure(S.ref, S.now, S.areas[i]) : null; };
  const map = () => S.sel < 0 && S.pick === null && S.res;      // 何も選んでいない間は、点の地図を見せる
  const paint = () => {
    const { w, h } = S.ref; sheet.width = w; sheet.height = h; const t = sheet.getContext('2d'), im = new ImageData(new Uint8ClampedArray((map() ? S.now : S.ref).data), w, h), d = im.data;
    if (S.sel < 0) return ground(im, t);
    for (let i = 0; i < d.length; i += 4) for (let c = 0; c < 3; c++) d[i + c] = d[i + c] * .35 + 160;
    S.got.forEach((r, i) => {
      if (!r || !S.areas[i].part.length) return;      // 色だけを測る場所は、塗らない
      const { box: [x0, y0, bw, bh], ref: A, now: B } = r[1];
      for (let y = 0; y < bh; y++) for (let x = 0; x < bw; x++) {
        const p = y * bw + x, m = A[p] && (!B || B[p]) ? 'both' : A[p] ? 'ref' : B?.[p] ? 'now' : null; if (m) d.set(RGB[m], ((y + y0) * w + x + x0) * 4);
      }
    });
    t.putImageData(im, 0, 0);
  };
  const ground = (im, t) => {      // 自動で分けた場所を塗る。地図は、緑が合格、赤は点が低いほど濃い
    const { A, w, h, f, n } = S.auto, B = S.res?.B, L = map() ? B : A, d = im.data, W = im.width, tint = Array(n).fill(null);
    if (map()) for (const r of S.res.rows) { const p = Math.round(Core.points(r)); tint[r.id] = p >= PASS ? [RGB.both, .35] : [RGB.ref, .12 + .78 * ((PASS - p) / PASS) ** .6]; }
    for (let y = 0; y < im.height; y++) for (let x = 0; x < W; x++) {
      const u = Math.floor(x / f), v = Math.floor(y / f), i = v * w + u, o = (y * W + x) * 4; let c = null, k = 1;
      if (map()) { const g = (d[o] + d[o + 1] + d[o + 2]) / 3 * .431 + 135; d[o] = d[o + 1] = d[o + 2] = g; [c, k] = tint[L[i]] || [null, 1]; }
      else { for (let q = 0; q < 3; q++) d[o + q] = d[o + q] * .35 + 160; if (S.pick !== null) { const a = A[i] === S.pick, b = B ? B[i] === S.pick : a; c = a && b ? RGB.both : a ? RGB.ref : b ? RGB.now : null; } }
      if (c) for (let q = 0; q < 3; q++) d[o + q] = d[o + q] * (1 - k) + c[q] * k;
      if (S.pick === null && ((x % f === 0 && u && L[i - 1] !== L[i]) || (y % f === 0 && v && L[i - w] !== L[i]))) d[o] = d[o + 1] = d[o + 2] = map() ? 255 : 70;
    }
    t.putImageData(im, 0, 0);
  };
  const found = (r, kind) => {      // 色を選ぶ間、部品と数えている所に、うすくのせる色
    const m = r[kind], [, , w, h] = r.box; if (!m) return null; if (r[`${kind}Tint`]) return r[`${kind}Tint`];
    const c = el('canvas', { width: w, height: h }), t = c.getContext('2d'), im = t.createImageData(w, h); m.forEach((v, i) => { if (v) im.data.set([...RGB.both, 150], i * 4); }); t.putImageData(im, 0, 0); return r[`${kind}Tint`] = c;
  };
  const again = () => { if (S.ref) { measure(S.sel); paint(); } panel(); draw(); };
  const all = () => { S.got = []; if (S.ref) { S.areas.forEach((_, i) => measure(i)); paint(); } panel(); draw(); };

  const select = (sel, pick) => { S.sel = sel; S.pick = pick; if (S.mode !== 'look') mode('look'); if (S.ref) paint(); panel(); draw(); };

  // ---- 絵を描く
  const at = ([x, y]) => [S.x + x * S.k, S.y + y * S.k];
  const place = () => {
    const w = cv.clientWidth, h = cv.clientHeight, r = devicePixelRatio || 1, W = Math.round(w * r), H = Math.round(h * r);
    if (cv.width !== W || cv.height !== H) { cv.width = W; cv.height = H; }
    if (S.fit && S.ref) { S.k = Math.min((w - 32) / S.ref.w, (h - 32) / S.ref.h); S.x = (w - S.ref.w * S.k) / 2; S.y = (h - S.ref.h * S.k) / 2; }
    g.setTransform(r, 0, 0, r, 0, 0); g.clearRect(0, 0, w, h);
  };
  const stroke = (pts, shut, on) => {
    g.beginPath(); pts.forEach((p, i) => g[i ? 'lineTo' : 'moveTo'](...at(p))); if (shut) g.closePath(); g.lineJoin = 'round';
    for (const [w, c] of [[on ? 4 : 3, '#000b'], [on ? 2 : 1.2, '#fff']]) { g.lineWidth = w; g.strokeStyle = c; g.stroke(); }
  };
  const dots = (pts, first = 4.5) => pts.forEach((p, i) => { g.beginPath(); g.arc(...at(p), i ? 4.5 : first, 0, 7); g.fillStyle = '#fff'; g.fill(); g.lineWidth = 1.5; g.strokeStyle = '#000'; g.stroke(); });
  const numbers = () => {      // 点の低い所から書く。重なる数字は、書かない
    const done = []; g.font = '600 15px system-ui, sans-serif'; g.textAlign = 'center'; g.textBaseline = 'middle'; g.lineJoin = 'round'; g.lineWidth = 4; g.strokeStyle = '#161616'; g.fillStyle = '#fff';
    for (const r of [...S.res.rows].sort((a, b) => Core.points(a) - Core.points(b))) {
      const [x, y] = at(r.spot.map(v => (v + .5) * S.auto.f)); if (done.some(([u, v]) => Math.abs(x - u) < 26 && Math.abs(y - v) < 18)) continue;
      done.push([x, y]); const t = Math.round(Core.points(r)); g.strokeText(t, x, y); g.fillText(t, x, y);
    }
  };
  const draw = () => {
    place(); document.querySelectorAll('[data-view]').forEach(b => { b.setAttribute('aria-pressed', b.dataset.view === S.view); b.disabled = !S.ref || (b.dataset.view === 'now' && !S.now); });
    $('#legend').hidden = S.view !== 'over' || !S.ref || !S.now; for (const k of ['map', 'three']) $(`#legend-${k}`).hidden = (k === 'map') !== !!map(); cv.style.cursor = S.mode === 'look' ? 'default' : 'crosshair'; if (!S.ref) return;
    const im = S.view === 'over' ? sheet : S.view === 'now' && S.now ? S.now.c : S.ref.c;
    g.imageSmoothingEnabled = S.k < 3; g.imageSmoothingQuality = 'high'; g.drawImage(im, S.x, S.y, S.ref.w * S.k, S.ref.h * S.k);
    const r = S.mode === 'part' || S.mode === 'other' ? S.got[S.sel]?.[1] : null, c = r && area().part.length && S.view !== 'over' ? found(r, S.view) : null;
    if (c) g.drawImage(c, S.x + r.box[0] * S.k, S.y + r.box[1] * S.k, c.width * S.k, c.height * S.k);
    if (map() && S.view === 'over') numbers();
    S.areas.forEach((a, i) => stroke(a.points, true, i === S.sel && !S.draft)); if (area() && !S.draft) dots(area().points);
    if (S.draft) { stroke(S.hover ? [...S.draft, S.hover] : S.draft, false, true); dots(S.draft, 7); }
  };

  // ---- 右の欄
  const pt = (name, v) => el('span', { className: 'pt' }, name, el('br'), el('strong', { textContent: v === null ? '—' : Math.round(v) }), v === null ? '' : '点', el('span', { className: v !== null && Math.round(v) >= PASS ? 'bar ok' : 'bar' }, el('i', { style: `width:${v ?? 0}%` })));
  const colors = (a, kind, name) => {
    const take = el('button', { className: 'take', textContent: S.mode === kind ? '選び終わる' : '絵から選ぶ', onclick: () => mode(S.mode === kind ? 'look' : kind) }); take.setAttribute('aria-pressed', S.mode === kind);
    const chip = (c, i) => { const b = el('button', { className: 'chip', style: `background:${c}`, title: `${c} を外す`, onclick: () => { keep(); a[kind].splice(i, 1); again(); } }); b.setAttribute('aria-label', `${name} ${c} を外す`); return b; };
    return el('div', { className: 'chips' }, el('span', { textContent: name }), el('div', {}, ...a[kind].map(chip)), take);
  };
  const texture = a => {
    const s = el('select', { id: 'blur', onchange: e => { keep(); a.blur = +e.target.value; again(); } }, el('option', { value: 6, textContent: '毛や布（細かいむらをならす）' }), el('option', { value: 2.5, textContent: '肌など、平らな所' }));
    if (![6, 2.5].includes(a.blur)) s.append(el('option', { value: a.blur, textContent: `ならし ${a.blur}` })); s.value = a.blur; return s;
  };
  const panel = () => {
    $('#ref-name').textContent = S.ref ? S.ref.name : 'ここへ置く'; $('#now-name').textContent = S.now ? S.now.name : 'ここへ置く'; $('#trial').hidden = !S.trial;
    document.querySelectorAll('[data-trial]').forEach(b => b.setAttribute('aria-pressed', b.dataset.trial === S.trial)); $('#undo').disabled = !S.past.length; $('#down').disabled = !S.areas.length || !S.ref; $('#add').disabled = !S.ref;
    const rows = S.res ? [...S.res.rows].sort((a, b) => Core.points(a) - Core.points(b)) : S.auto ? S.auto.rows : [];
    $('#sum').hidden = !S.auto; if (S.auto) { $('#all').textContent = S.res ? `${Math.round(Whole.mean(S.res.rows))}点` : '—'; $('#count').textContent = S.res ? `${rows.length}か所のうち、${rows.filter(r => Math.round(Core.points(r)) >= PASS).length}か所が合格` : `${rows.length}か所に分けた`; }
    list.hidden = !S.areas.length;
    list.replaceChildren(...S.areas.map((a, i) => {
      const r = S.now ? S.got[i]?.[0] : null, words = !ready(a) ? ['部品でない色も、絵から選ぶ'] : r ? Core.advice(r) : [], li = el('li');
      li.append(el('button', { className: 'row', onclick: () => select(i, null) }, el('b', { textContent: a.name }), pt('形', r ? r.shape : null), pt('色', r ? r.color : null)));
      if (words.length) li.append(el('p', { className: 'hint', textContent: words.join('、') }));
      if (i === S.sel) li.append(el('div', { className: 'edit' },
        el('label', {}, '名前', el('input', { type: 'text', id: 'name', value: a.name, onchange: e => { keep(); const want = e.target.value.trim() || a.name; a.name = only(want, a); if (a.name !== want) say(`「${want}」はもうあるので、「${a.name}」にしました`); panel(); } })),
        colors(a, 'part', '部品の色'), colors(a, 'other', '部品でない色'), el('label', {}, '質感', texture(a)),
        el('div', { className: 'ends' }, el('button', { className: 'link', textContent: '囲み直す', onclick: () => start(i) }), el('button', { className: 'link', textContent: 'この場所を消す', onclick: () => { keep(); S.areas.splice(i, 1); S.sel = -1; all(); } }))));
      return li;
    }));
    $('#auto').replaceChildren(...rows.map(r => {
      const li = el('li', { className: r.id === S.pick ? 'on' : '' }), b = el('button', { className: 'row', onclick: () => select(-1, r.id === S.pick ? null : r.id) }, el('b', { textContent: r.name }), pt('形', r.shape), pt('色', r.color)); b.setAttribute('aria-pressed', r.id === S.pick);
      li.append(b); if (S.res && Math.round(Core.points(r)) < PASS) li.append(el('p', { className: 'hint', textContent: Core.advice(r).join('、') })); return li;
    }));
  };
  const TIPS = { draw: '測りたい部品を、少し広めに囲む。最初の点を押すと閉じる', part: '部品の色を押す。明るい所、暗い所、中間の3か所くらい', other: '部品でない色を押す。となりの肌や、背景など', look: '' };
  const mode = m => { S.draft = m === 'draw' ? [] : null; S.hover = null; S.mode = m; if ((m === 'part' || m === 'other') && S.view === 'over') S.view = 'ref'; say(TIPS[m]); panel(); draw(); };
  const start = (redo = null) => { S.redo = redo; S.pick = null; S.view = 'ref'; mode('draw'); cv.focus(); };
  const close = () => {
    const pts = S.draft; if (!pts || pts.length < 3) return; keep();
    if (S.redo !== null) { S.areas[S.redo].points = pts; mode('look'); return all(); }
    let n = 1; while (S.areas.some(a => a.name === `場所${n}`)) n++;
    S.areas.push({ name: `場所${n}`, points: pts, part: [], other: [], blur: 6 }); S.sel = S.areas.length - 1; mode('part'); all();
  };

  // ---- 手の動き
  const on = e => { const b = cv.getBoundingClientRect(); return [e.clientX - b.left, e.clientY - b.top]; };
  const clip = (v, n) => Math.round(Math.min(Math.max(v, 0), n) * 10) / 10, spot = ([x, y]) => [clip((x - S.x) / S.k, S.ref.w), clip((y - S.y) / S.k, S.ref.h)];
  const grab = ([x, y], pts) => pts.findIndex(p => { const [u, v] = at(p); return Math.hypot(u - x, v - y) < 11; });
  const sample = ([x, y]) => {      // 押した所のまわりの、平均の色
    const im = S.view === 'now' && S.now ? S.now : S.ref, r = Math.max(1, Math.round(Math.max(im.w, im.h) / 750)), c = [0, 0, 0]; let n = 0; x = Math.floor(x); y = Math.floor(y);
    for (let j = y - r; j <= y + r; j++) for (let i = x - r; i <= x + r; i++) if (i >= 0 && j >= 0 && i < im.w && j < im.h) { n++; for (let q = 0; q < 3; q++) c[q] += im.data[(j * im.w + i) * 4 + q]; }
    return '#' + c.map(v => Math.round(v / n).toString(16).padStart(2, '0')).join('');
  };
  const within = ([x, y], pts) => pts.reduce((z, [ax, ay], i) => { const [bx, by] = pts[(i + 1) % pts.length]; return (ay > y) !== (by > y) && x < (bx - ax) * (y - ay) / (by - ay) + ax ? !z : z; }, false);
  let hold = null, space = false;
  cv.addEventListener('pointerdown', e => {
    if (!S.ref) return; const p = on(e); cv.setPointerCapture(e.pointerId);
    if (e.button === 1 || space) { hold = { pan: p, x: S.x, y: S.y }; return e.preventDefault(); }
    if (e.button) return;
    if (S.draft) { if (S.draft.length > 2 && grab(p, S.draft) === 0) return close(); S.draft.push(spot(p)); return draw(); }
    if (S.mode !== 'look') { keep(); area()[S.mode].push(sample(spot(p))); return again(); }
    const i = area() ? grab(p, area().points) : -1; if (i >= 0) { keep(); hold = { i }; return; }
    const n = S.areas.findIndex(a => within(spot(p), a.points)); if (n >= 0 && n !== S.sel) select(n, null); else hold = { pan: p, x: S.x, y: S.y, tap: true };
  });
  cv.addEventListener('pointermove', e => {
    if (!S.ref) return; const p = on(e);
    if (hold?.tap && Math.hypot(p[0] - hold.pan[0], p[1] - hold.pan[1]) < 4) return;
    if (hold?.pan) { hold.tap = false; S.fit = false; S.x = hold.x + p[0] - hold.pan[0]; S.y = hold.y + p[1] - hold.pan[1]; draw(); }
    else if (hold) { area().points[hold.i] = spot(p); draw(); }
    else if (S.draft?.length) { S.hover = S.draft.length > 2 && grab(p, S.draft) === 0 ? S.draft[0] : spot(p); draw(); }
  });
  cv.addEventListener('pointerup', () => {
    const h = hold; hold = null; if (h && !h.pan) return again(); if (!h?.tap || !S.auto) return;
    const x = (h.pan[0] - S.x) / S.k, y = (h.pan[1] - S.y) / S.k; if (x < 0 || y < 0 || x >= S.ref.w || y >= S.ref.h) return select(-1, null);
    const L = S.res && (S.view === 'now' || map()) ? S.res.B : S.auto.A, id = L[Math.floor(y / S.auto.f) * S.auto.w + Math.floor(x / S.auto.f)]; if (S.view !== 'over') S.view = 'over'; select(-1, id === S.pick ? null : id);
  });
  const scale = (f, [x, y]) => { const k = Math.min(Math.max(S.k * f, .05), 24); S.x = x - (x - S.x) * k / S.k; S.y = y - (y - S.y) * k / S.k; S.k = k; S.fit = false; draw(); };
  cv.addEventListener('wheel', e => { if (!S.ref) return; e.preventDefault(); if (e.ctrlKey || e.metaKey) scale(Math.exp(-e.deltaY * .01), on(e)); else { S.fit = false; S.x -= e.deltaX; S.y -= e.deltaY; draw(); } }, { passive: false });
  $('#zoom').addEventListener('click', e => { const z = e.target.dataset.zoom; if (z === 'fit') { S.fit = true; draw(); } else if (z) scale(z === 'in' ? 1.4 : 1 / 1.4, [cv.clientWidth / 2, cv.clientHeight / 2]); });
  $('#tabs').addEventListener('click', e => { const v = e.target.dataset.view; if (v) { S.view = v; draw(); } });
  addEventListener('keydown', e => {
    if (e.target.matches('input, select')) return; const k = e.key, cmd = e.metaKey || e.ctrlKey;
    if (k === ' ' && document.activeElement === cv) { space = true; e.preventDefault(); }
    else if (cmd && k === 'z') { e.preventDefault(); undo(); }
    else if (k === 'Escape') S.mode === 'look' ? select(-1, null) : mode('look');
    else if (k === 'Enter' && S.draft && document.activeElement === cv) close();
    else if (k === 'Backspace' && S.draft?.length) { S.draft.pop(); draw(); }
    else if (!cmd && S.ref && ['1', '2', '3'].includes(k)) { const v = ['ref', 'now', 'over'][k - 1]; if (v !== 'now' || S.now) { S.view = v; draw(); } }
  });
  addEventListener('keyup', e => { if (e.key === ' ') space = false; });
  $('#add').onclick = () => start(); $('#undo').onclick = undo;
  for (const [id, kind] of [['#ref-file', 'ref'], ['#now-file', 'now']]) {
    $(id).onchange = async e => { const f = e.target.files[0]; if (f) await open(kind, f); e.target.value = ''; };
    $(id).parentElement.addEventListener('drop', e => { e.preventDefault(); e.stopPropagation(); $('#stage').classList.remove('drop'); if (e.dataTransfer.files[0]) open(kind, e.dataTransfer.files[0]); });
  }
  $('#json-file').onchange = async e => { const f = e.target.files[0]; if (f) await openJson(f); e.target.value = ''; };
  addEventListener('dragover', e => { e.preventDefault(); $('#stage').classList.add('drop'); }); addEventListener('dragleave', e => { if (!e.relatedTarget) $('#stage').classList.remove('drop'); });
  addEventListener('drop', e => { e.preventDefault(); $('#stage').classList.remove('drop'); drop([...e.dataTransfer.files]); });
  const saved = () => JSON.stringify({ ref: S.ref.name, pass: PASS, areas: S.areas }, null, 1).replace(/\[\s+([-\d.]+),\s+([-\d.]+)\s+\]/g, '[$1, $2]');
  $('#down').onclick = () => { const lack = S.areas.find(a => a.part.length && !a.other.length); if (lack) { say(`「${lack.name}」に、部品でない色も選んでください`); return; } const u = URL.createObjectURL(new Blob([saved()], { type: 'application/json' })), a = el('a', { href: u, download: S.ref.name.replace(/\.\w+$/, '') + '.json' }); a.click(); setTimeout(() => URL.revokeObjectURL(u), 1000); };
  new ResizeObserver(draw).observe(cv);

  // ---- お試し
  const trial = async name => { S.ref = await picture(SAMPLE.ref, SAMPLE.json.ref); S.now = await picture(SAMPLE[name], `${name}.jpg`, S.ref); Object.assign(S, { trial: name, view: 'over', areas: [], past: [], sel: -1, pick: null, auto: Whole.read(S.ref) }); S.res = Whole.measure(S.auto, S.now); mode('look'); all(); };
  document.querySelectorAll('[data-trial]').forEach(b => { b.onclick = () => trial(b.dataset.trial); });
  if (typeof SAMPLE !== 'undefined') trial('before'); else { panel(); draw(); }
}
