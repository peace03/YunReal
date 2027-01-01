// Builds tear film, lid shelf and caruncle for other eyelids with the untouched functions of Nobody (MIT).
// usage: node eye_parts.mjs <src/goz/kapak.ts of Nobody> <curves .json> <out folder>
// curves: {"left": {"ustOn": [[x, y, z] x 96], ...}, "right": {...}} in mm around the centre of the eyeball, from the nose outwards.
import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const [source, curves, out] = process.argv.slice(2);
const { egriPaket, siviAg, rafAg, pinarAg } = await import(pathToFileURL(path.resolve(source)).href);
const eyes = JSON.parse(fs.readFileSync(curves, 'utf8'));
fs.mkdirSync(out, { recursive: true });
for (const side of ['left', 'right']) {
  const e = eyes[side], turn = e.turn, parts = [siviAg(e, 0.30 + 0.25 * e.wet, turn), rafAg(e, turn), pinarAg(e, turn)];
  const join = (key) => Buffer.concat(parts.map((p) => Buffer.from(p[key].buffer, p[key].byteOffset, p[key].byteLength)));
  fs.writeFileSync(path.join(out, `${side}_positions.bin`), join('konum'));
  fs.writeFileSync(path.join(out, `${side}_normals.bin`), join('normal'));
  fs.writeFileSync(path.join(out, `${side}_params.bin`), join('ek'));
  fs.writeFileSync(path.join(out, `${side}_packed.bin`), Buffer.from(egriPaket(e).buffer));
  console.log(side, parts.map((p) => p.konum.length / 3).join(' '));
}
