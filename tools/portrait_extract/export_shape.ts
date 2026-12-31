// Writes the control mesh, its three Catmull-Clark levels, the neutral template and the default person of Nobody as plain arrays.
// Bundled with bundle.mjs (mode node), then: node export_shape.mjs <out folder>
import fs from 'node:fs';
import { kafesKur } from '@nobody/kafes/ag.ts';
import { bolum } from '@nobody/kafes/bolme.ts';
import { GOZLER } from '@nobody/kafes/hedef.ts';
import { temelKur } from '@nobody/kafes/kafa.ts';
import { esBol, esKafes } from '@nobody/kafes/izdus.ts';

const out = process.argv[2], cage = kafesKur(), base = temelKur();
const save = (name: string, a: ArrayBufferView) => fs.writeFileSync(`${out}/${name}.bin`, Buffer.from(a.buffer, a.byteOffset, a.byteLength));
let level: { n: number; q: ArrayLike<number>; sert: Map<number, number> } = cage, mirror = esKafes(cage);
save('q0', Uint32Array.from(cage.q));
save('mirror0', Uint32Array.from(mirror.v));
for (let i = 1; i < 4; i++) { const b = bolum(level); mirror = esBol(mirror, b); save(`q${i}`, b.q); save(`mirror${i}`, Uint32Array.from(mirror.v)); level = b; }
const f = base.sabit;
save('template', Float64Array.from(base.S)); save('person', base.kur(58)); save('person_closed', base.kur(58, true));
save('weld', base.asil); save('uv', f.uv); save('triangles', f.ucgen); save('region', f.bolge); save('part', base.parca);
save('vertex_first', f.asil);
fs.writeFileSync(`${out}/shape.json`, JSON.stringify({ n0: cage.n, names: cage.adlar, quad_part: cage.parca, parts: base.adlar, eyes: GOZLER, points: f.nokta, curves: Object.fromEntries(Object.entries(f.egri).map(([k, v]) => [k, Array.from(v)])) }));
