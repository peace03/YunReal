// 見本を100点として、いまの絵の「形」と「色」を測る。refscore/measure.py と同じ計算
// 絵は {w, h, data}。data は RGBA の並び（canvas の getImageData と同じ）
const Core = (() => {
  const SIZE = 1500, FINE = 1.2, STEEP = 4;

  const ramp = s => {
    const r = Math.max(Math.ceil(3 * s), 1), w = [];
    for (let i = -r; i <= r; i++) w.push(Math.exp(-.5 * (i / s) ** 2));
    const t = w.reduce((a, b) => a + b); return w.map(v => v / t);
  };
  const mirror = (i, n) => { if (n === 1) return 0; const p = 2 * n - 2; i = ((i % p) + p) % p; return i < n ? i : p - i; };

  const smooth = (a, w, h, s) => {
    const k = ramp(s), r = k.length >> 1;
    for (const [n, m, step, line] of [[h, w, w, 1], [w, h, 1, w]]) {
      const out = new Float64Array(a.length), at = new Int32Array(n + 2 * r);
      for (let i = 0; i < at.length; i++) at[i] = mirror(i - r, n) * step * 3;
      for (let j = 0; j < m; j++) for (let i = 0; i < n; i++) {
        let x = 0, y = 0, z = 0; const o = j * line * 3;
        for (let q = 0; q < k.length; q++) { const p = o + at[i + q], v = k[q]; x += v * a[p]; y += v * a[p + 1]; z += v * a[p + 2]; }
        const p = o + i * step * 3; out[p] = x; out[p + 1] = y; out[p + 2] = z;
      }
      a = out;
    }
    return a;
  };

  const lin = v => v > .04045 ? ((v + .055) / 1.055) ** 2.4 : v / 12.92, f = v => v > .008856 ? Math.cbrt(v) : 7.787 * v + 16 / 116;
  const lab = (r, g, b) => {
    r = lin(r); g = lin(g); b = lin(b);
    const x = f((.412453 * r + .357580 * g + .180423 * b) / .950456), y = f(.212671 * r + .715160 * g + .072169 * b), z = f((.019334 * r + .119193 * g + .950227 * b) / 1.088754);
    return [116 * y - 16, 500 * (x - y), 200 * (y - z)];
  };
  const hex = c => lab(...[1, 3, 5].map(i => parseInt(c.slice(i, i + 2), 16) / 255));

  const inside = (pts, x0, y0, w, h) => {
    const z = new Uint8Array(w * h);
    pts.forEach(([ax, ay], i) => {
      const [bx, by] = pts[(i + 1) % pts.length]; if (ay === by) return;
      for (let j = 0; j < h; j++) {
        const y = y0 + j + .5; if ((ay > y) === (by > y)) continue;
        const e = (bx - ax) * (y - ay) / (by - ay) + ax;
        for (let k = 0; k < w && x0 + k + .5 < e; k++) z[j * w + k] ^= 1;
      }
    });
    return z;
  };

  const crop = (im, x0, y0, w, h) => {
    const a = new Float64Array(w * h * 3);
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) { const p = ((y + y0) * im.w + x + x0) * 4, q = (y * w + x) * 3; for (let c = 0; c < 3; c++) a[q + c] = im.data[p + c] / 255; }
    return a;
  };
  const near = (l, cs) => { let m = Infinity; for (const c of cs) m = Math.min(m, (l[0] - c[0]) ** 2 + (l[1] - c[1]) ** 2 + (l[2] - c[2]) ** 2); return m; };

  const median = v => { if (!v.length) return null; v = Float64Array.from(v).sort((a, b) => a - b); const m = v.length >> 1; return v.length % 2 ? v[m] : (v[m - 1] + v[m]) / 2; };
  const shift = (A, B, w, h) => {
    const scan = (n, m, at) => {
      const lo = [], hi = [];
      for (let j = 0; j < m; j++) {
        const e = [A, B].map(M => { let a = -1, b = -1; for (let i = 0; i < n; i++) if (M[at(i, j)]) { if (a < 0) a = i; b = i; } return [a, b]; });
        if (e[0][0] >= 0 && e[1][0] >= 0) { lo.push(e[1][0] - e[0][0]); hi.push(e[1][1] - e[0][1]); }
      }
      return [median(lo), median(hi)];
    };
    const [left, right] = scan(w, h, (i, j) => j * w + i), [top, bottom] = scan(h, w, (i, j) => i * w + j);
    return { left, right, top, bottom };
  };

  // now がない時は、見本の中で部品がどこに見つかったか（印だけ）を返す
  const measure = (ref, now, area) => {
    const k = Math.max(ref.w, ref.h) / SIZE, fine = FINE * k, wide = (area.blur ?? 6) * k, pad = Math.ceil(3 * Math.max(fine, wide)) + 2;
    const xs = area.points.map(p => p[0]), ys = area.points.map(p => p[1]);
    const x0 = Math.max(Math.floor(Math.min(...xs)) - pad, 0), y0 = Math.max(Math.floor(Math.min(...ys)) - pad, 0);
    const w = Math.min(Math.ceil(Math.max(...xs)) + pad, ref.w) - x0, h = Math.min(Math.ceil(Math.max(...ys)) + pad, ref.h) - y0, n = w * h;
    const z = inside(area.points, x0, y0, w, h), whole = !area.part?.length, part = (area.part || []).map(hex), other = (area.other || []).map(hex);
    const find = a => {
      if (whole) return z;
      const s = smooth(a, w, h, fine), m = new Uint8Array(n);
      for (let i = 0; i < n; i++) if (z[i]) { const l = lab(s[i * 3], s[i * 3 + 1], s[i * 3 + 2]); m[i] = near(l, part) < near(l, other) ? 1 : 0; }
      return m;
    };
    const a = crop(ref, x0, y0, w, h), A = find(a), mark = { box: [x0, y0, w, h], ref: A, now: null, area: z };
    const r = { shape: null, color: null, light: null, red: null, yellow: null, left: null, right: null, top: null, bottom: null };
    if (!now) return [r, mark];
    const b = crop(now, x0, y0, w, h), B = find(b); mark.now = B;
    let nA = 0, both = 0, either = 0;
    for (let i = 0; i < n; i++) { nA += A[i]; both += A[i] & B[i]; either += A[i] | B[i]; }
    if (!whole && nA) { r.shape = 100 * both / either; Object.assign(r, shift(A, B, w, h)); }
    if (both) {
      const p = smooth(a, w, h, wide), q = smooth(b, w, h, wide); let e = 0; const d = [0, 0, 0];
      for (let i = 0; i < n; i++) if (A[i] & B[i]) {
        const u = lab(p[i * 3], p[i * 3 + 1], p[i * 3 + 2]), v = lab(q[i * 3], q[i * 3 + 1], q[i * 3 + 2]), g = [v[0] - u[0], v[1] - u[1], v[2] - u[2]];
        e += Math.hypot(...g); g.forEach((x, c) => { d[c] += x; });
      }
      r.color = Math.max(100 - STEEP * e / both, 0); [r.light, r.red, r.yellow] = d.map(v => v / both);
    } else if (nA) r.color = 0;
    return [r, mark];
  };

  const points = r => { const v = [r.shape, r.color].filter(x => x !== null); return v.length ? Math.min(...v) : null; };
  const advice = r => {
    if (r.shape === null && r.color === null) return ['見本の中に、部品の色が見つからない'];
    const out = [];
    for (const [k, name, plus, minus] of [['left', '左のふち', '右', '左'], ['right', '右のふち', '右', '左'], ['top', '上のふち', '下', '上'], ['bottom', '下のふち', '下', '上']])
      if (r[k] !== null && Math.abs(r[k]) >= 2) out.push(`${name}が${Math.round(Math.abs(r[k]))}画素${r[k] > 0 ? plus : minus}`);
    for (const [k, plus, minus] of [['light', '明るすぎる', '暗すぎる'], ['red', '赤みが強い', '赤みが足りない'], ['yellow', '黄みが強い', '黄みが足りない']])
      if (r[k] !== null && Math.abs(r[k]) >= 1.5) out.push(`${r[k] > 0 ? plus : minus}（${r[k] > 0 ? '+' : ''}${r[k].toFixed(1)}）`);
    return out;
  };
  return { measure, points, advice, lab, hex, smooth, median, shift };
})();
if (typeof module !== 'undefined') module.exports = Core;
