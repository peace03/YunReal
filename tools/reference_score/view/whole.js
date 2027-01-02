// 見本の絵を、色のまとまりで場所に分けて、絵全体に点をつける。refscore/whole.py と同じ計算（説明もそちら）
const Whole = (() => {
  const C0 = typeof module !== 'undefined' ? require('./core.js') : Core;
  const LONG = 800, CELL = 12, SOFT = 1.5, JOIN = 2.4, LEAST = .0012, THIN = 5, REACH = 4, FAR = .4, DRIFT = 15, PLAIN = 4, STEEP = 4;
  const { smooth, lab, median, shift } = C0;

  const shrink = im => {
    const f = Math.max(1, Math.ceil(Math.max(im.w, im.h) / LONG)), w = Math.ceil(im.w / f), h = Math.ceil(im.h / f), a = new Float64Array(w * h * 3);
    for (let y = 0; y < h * f; y++) for (let x = 0; x < w * f; x++) {
      const p = (Math.min(y, im.h - 1) * im.w + Math.min(x, im.w - 1)) * 4, q = (Math.floor(y / f) * w + Math.floor(x / f)) * 3; for (let c = 0; c < 3; c++) a[q + c] += im.data[p + c] / 255;
    }
    for (let i = 0; i < a.length; i++) a[i] /= f * f; return { a, w, h, f };
  };
  const labs = (a, w, h, s) => { const b = smooth(a, w, h, s), o = new Float64Array(b.length); for (let i = 0; i < b.length; i += 3) { const l = lab(b[i], b[i + 1], b[i + 2]); o[i] = l[0]; o[i + 1] = l[1]; o[i + 2] = l[2]; } return o; };
  const grid = (h, w) => [Math.max(1, Math.floor(h / CELL + .5)), Math.max(1, Math.floor(w / CELL + .5))];

  const nearest = (L, w, h, C, P, reach, far) => {      // 画素ごとに、いちばん近い粒の番号
    const [gh, gw] = grid(h, w), who = new Int32Array(w * h), k = far * far;
    for (let y = 0; y < h; y++) {
      const cy = Math.floor(y * gh / h), y0 = Math.max(cy - reach, 0), y1 = Math.min(cy + reach, gh - 1);
      for (let x = 0; x < w; x++) {
        const cx = Math.floor(x * gw / w), x0 = Math.max(cx - reach, 0), x1 = Math.min(cx + reach, gw - 1), p = (y * w + x) * 3, a = L[p], b = L[p + 1], c = L[p + 2]; let best = Infinity, at = 0;
        for (let gy = y0; gy <= y1; gy++) for (let gx = x0; gx <= x1; gx++) {
          const i = gy * gw + gx, u = a - C[i * 3], v = b - C[i * 3 + 1], t = c - C[i * 3 + 2], r = y - P[i * 2], s = x - P[i * 2 + 1], d = u * u + v * v + t * t + k * (r * r + s * s);
          if (d < best) { best = d; at = i; }
        }
        who[y * w + x] = at;
      }
    }
    return who;
  };

  const less = (a, b) => { for (let i = 0; i < 5; i++) if (a[i] !== b[i]) return a[i] < b[i]; return false; };
  class Heap {
    constructor() { this.v = []; }
    push(e) { const v = this.v; let i = v.length; v.push(e); while (i) { const p = (i - 1) >> 1; if (!less(e, v[p])) break; v[i] = v[p]; i = p; } v[i] = e; }
    pop() { const v = this.v, top = v[0], e = v.pop(); if (v.length) { let i = 0; for (;;) { let c = 2 * i + 1; if (c >= v.length) break; if (c + 1 < v.length && less(v[c + 1], v[c])) c++; if (!less(v[c], e)) break; v[i] = v[c]; i = c; } v[i] = e; } return top; }
  }

  const split = (L, w, h) => {
    const [gh, gw] = grid(h, w), n = gh * gw, C = new Float64Array(n * 3), P = new Float64Array(n * 2), total = w * h; let who = new Int32Array(total), N;
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) who[y * w + x] = Math.floor(y * gh / h) * gw + Math.floor(x * gw / w);
    for (let turn = 0; turn < 7; turn++) {
      N = new Float64Array(n); const c = new Float64Array(n * 3), p = new Float64Array(n * 2);
      for (let i = 0; i < total; i++) { const g = who[i]; N[g]++; c[g * 3] += L[i * 3]; c[g * 3 + 1] += L[i * 3 + 1]; c[g * 3 + 2] += L[i * 3 + 2]; p[g * 2] += Math.floor(i / w); p[g * 2 + 1] += i % w; }
      for (let g = 0; g < n; g++) if (N[g]) { for (let q = 0; q < 3; q++) C[g * 3 + q] = c[g * 3 + q] / N[g]; for (let q = 0; q < 2; q++) P[g * 2 + q] = p[g * 2 + q] / N[g]; }
      if (turn < 6) who = nearest(L, w, h, C, P, 1, 1);
    }
    const links = Array.from({ length: n }, () => new Map()), touch = (a, b) => { if (a !== b) { links[a].set(b, (links[a].get(b) || 0) + 1); links[b].set(a, (links[b].get(a) || 0) + 1); } };
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) { const i = y * w + x; if (x + 1 < w) touch(who[i], who[i + 1]); if (y + 1 < h) touch(who[i], who[i + w]); }
    const size = N.slice(), color = C.slice(), root = Array.from({ length: n }, (_, i) => i), age = new Int32Array(n);
    const gap = (i, j) => Math.sqrt((color[i * 3] - color[j * 3]) ** 2 + (color[i * 3 + 1] - color[j * 3 + 1]) ** 2 + (color[i * 3 + 2] - color[j * 3 + 2]) ** 2);
    const cost = (i, j) => gap(i, j) * (size[i] * size[j] / (size[i] + size[j]) / total) ** .25;
    const join = (i, j) => {
      for (let q = 0; q < 3; q++) color[i * 3 + q] = (color[i * 3 + q] * size[i] + color[j * 3 + q] * size[j]) / (size[i] + size[j]);
      size[i] += size[j]; size[j] = 0; root[j] = i; age[i]++; age[j]++;
      for (const [k, long] of links[j]) { links[k].delete(j); if (k !== i) { const v = (links[i].get(k) || 0) + long; links[i].set(k, v); links[k].set(i, v); } }
      links[j] = new Map();
    };
    const heap = new Heap(); for (let i = 0; i < n; i++) for (const j of links[i].keys()) if (i < j) heap.push([cost(i, j), i, j, 0, 0]);
    while (heap.v.length) {
      const [c, i, j, a, b] = heap.pop(); if (c > JOIN) break; if (age[i] !== a || age[j] !== b || root[i] !== i || root[j] !== j) continue;
      join(i, j); for (const k of links[i].keys()) { const p = Math.min(i, k), q = Math.max(i, k); heap.push([cost(p, q), p, q, age[p], age[q]]); }
    }
    const slim = i => { let t = 0; for (const v of links[i].values()) t += v; return 2 * size[i] / t < THIN; };
    for (;;) {
      let i = -1; for (let g = 0; g < n; g++) if (root[g] === g && size[g] > 0 && links[g].size && (size[g] < LEAST * total || slim(g)) && (i < 0 || size[g] < size[i])) i = g;
      if (i < 0) break; let j = -1, d = Infinity; for (const k of links[i].keys()) { const e = gap(i, k); if (e < d || (e === d && k < j)) { d = e; j = k; } }
      join(Math.min(i, j), Math.max(i, j));
    }
    const top = i => { while (root[i] !== i) i = root[i]; return i; }, tops = root.map((_, i) => top(i)), order = [...new Set(tops)].filter(t => size[t] > 0).sort((a, b) => size[b] - size[a] || a - b), num = new Map(order.map((t, k) => [t, k]));
    return { C, P, group: tops.map(t => num.get(t) ?? 0) };
  };

  const HUES = [[48, '赤'], [85, 'だいだい'], [107, '黄'], [170, '緑'], [225, '青緑'], [312, '青'], [345, '紫'], [361, '赤']];
  const word = ([L, a, b]) => {
    const s = Math.hypot(a, b), q = (Math.atan2(b, a) * 180 / Math.PI % 360 + 360) % 360;
    if (s < 7) return L > 88 ? '白' : L > 65 ? '明るい灰' : L > 35 ? '灰' : '黒';
    if (L < 18) return '黒';
    if (q >= 40 && q < 107 && s < 14 && L > 88) return 'クリーム色';
    if (q >= 20 && q < 95 && s < 45) return L > 60 ? (s < 30 ? '肌色' : 'うすいだいだい') : L > 32 ? '茶' : 'こげ茶';
    return HUES.find(([d]) => q < d)[1];
  };

  // 無地か。真ん中の色から離れた画素が、1割より少ない
  const flat = (L, A, id) => {
    const v = [[], [], []]; for (let i = 0; i < A.length; i++) if (A[i] === id) for (let q = 0; q < 3; q++) v[q].push(L[i * 3 + q]);
    const m = v.map(median); let far = 0; for (let i = 0; i < v[0].length; i++) far += Math.hypot(v[0][i] - m[0], v[1][i] - m[1], v[2][i] - m[2]) > PLAIN; return far / v[0].length < .1;
  };

  // 見本を場所に分ける。何度でも使える
  const read = ref => {
    const { a, w, h, f } = shrink(ref), L = labs(a, w, h, SOFT), { C, P, group } = split(L, w, h), A = nearest(L, w, h, C, P, REACH, FAR).map(i => group[i]), n = Math.max(...group) + 1;
    const at = Array.from({ length: n }, () => ({ n: 0, y: 0, x: 0, c: [0, 0, 0], y0: h, x0: w, x1: -1, d: Infinity, spot: null }));
    for (let i = 0; i < A.length; i++) { const r = at[A[i]], y = Math.floor(i / w), x = i % w; r.n++; r.y += y; r.x += x; for (let q = 0; q < 3; q++) r.c[q] += L[i * 3 + q]; r.y0 = Math.min(r.y0, y); r.x0 = Math.min(r.x0, x); r.x1 = Math.max(r.x1, x); }
    for (let i = 0; i < A.length; i++) { const r = at[A[i]], d = (Math.floor(i / w) - r.y / r.n) ** 2 + (i % w - r.x / r.n) ** 2; if (d < r.d) { r.d = d; r.spot = [i % w, Math.floor(i / w)]; } }
    const used = {}, rows = [];
    at.forEach((r, id) => {
      if (!r.n) return; const y = r.y / r.n / h, x = r.x / r.n / w, c = word(r.c.map(v => v / r.n));
      const t = r.y0 === 0 && r.x0 === 0 && r.x1 === w - 1 ? '背景の' + c : (y < 1 / 3 ? '上' : y >= 2 / 3 ? '下' : '中') + (x < 1 / 3 ? '左' : x >= 2 / 3 ? '右' : '央') + 'の' + c; used[t] = (used[t] || 0) + 1;
      const plain = t.startsWith('背景') && flat(L, A, id);
      rows.push({ id, name: used[t] === 1 ? t : t + used[t], area: r.n / (w * h), plain, spot: r.spot, shape: null, color: null, light: null, red: null, yellow: null, left: null, right: null, top: null, bottom: null });
    });
    return { a, w, h, f, L, C, P, group, A, n, rows };
  };

  const measure = (R, now) => {
    const { w, h, f, L, A } = R, b = shrink(now).a, M = labs(b, w, h, SOFT), C = R.C.slice(), off = [];
    const kept = Array.from({ length: R.n }, () => [[], [], []]); for (let i = 0; i < A.length; i++) for (let q = 0; q < 3; q++) kept[A[i]][q].push(M[i * 3 + q] - L[i * 3 + q]);
    for (const v of kept) { const d = v[0].length ? v.map(median) : [0, 0, 0], s = Math.min(1, DRIFT / Math.max(Math.hypot(...d), 1e-9)); off.push(d.map(x => x * s)); }
    R.group.forEach((g, i) => { for (let q = 0; q < 3; q++) C[i * 3 + q] += off[g][q]; });
    const B = nearest(M, w, h, C, R.P, REACH, FAR).map(i => R.group[i]), wide = 6 * Math.max(h, w) / 1500, p = labs(R.a, w, h, wide), q = labs(b, w, h, wide), z = new Uint8Array(w * h), y = new Uint8Array(w * h);
    const rows = R.rows.map(row => {
      let a = 0, both = 0, either = 0; for (let i = 0; i < A.length; i++) { z[i] = A[i] === row.id ? 1 : 0; y[i] = B[i] === row.id ? 1 : 0; a += z[i]; both += z[i] & y[i]; either += z[i] | y[i]; }
      const r = { ...row, shape: 100 * both / either }, s = shift(z, y, w, h), all = both < .2 * a, d = [0, 0, 0]; let e = 0, m = 0; for (const k in s) r[k] = s[k] === null ? null : s[k] * f;
      for (let i = 0; i < A.length; i++) if (z[i] && (all || y[i])) { m++; const g = [0, 1, 2].map(c => q[i * 3 + c] - p[i * 3 + c]); e += Math.hypot(...g); g.forEach((v, c) => { d[c] += v; }); }
      r.color = Math.max(100 - STEEP * e / m, 0); [r.light, r.red, r.yellow] = d.map(v => v / m); return r;
    });
    return { rows, B };
  };
  // 無地の背景は、いつも満点に近く、全体を高く見せるだけなので、数えない
  const mean = all => { const some = all.filter(r => !r.plain), rows = some.length ? some : all; return rows.reduce((s, r) => s + C0.points(r) * Math.sqrt(r.area), 0) / rows.reduce((s, r) => s + Math.sqrt(r.area), 0); };
  return { read, measure, mean };
})();
if (typeof module !== 'undefined') module.exports = Whole;
