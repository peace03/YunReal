// Bundles the MIT sources of "Nobody" (EddizEge/nobody) with other number tables, without touching or running anything inside that checkout.
// usage: node bundle.mjs <esbuild package> <nobody checkout> <tables folder or -> page <out folder>      single page for a headless browser
//        node bundle.mjs <esbuild package> <nobody checkout> <tables folder or -> node <entry .ts> <out .mjs>
// The tables folder mirrors src/: <tables>/doku/ogrenci.ts replaces src/doku/ogrenci.ts. A file that ends in .patch.json holds [[old, new], ...] text replacements.
import fs from 'node:fs';
import path from 'node:path';
import { createRequire } from 'node:module';

const [pkg, checkout, tables, mode, a, b] = process.argv.slice(2);
const esbuild = createRequire(import.meta.url)(path.resolve(pkg)), root = path.resolve(checkout), src = path.join(root, 'src');
const slash = (p) => p.replace(/\\/g, '/');

function source(file) {
  const rel = path.relative(src, file), own = tables !== '-' && !rel.startsWith('..') ? path.join(path.resolve(tables), rel) : null;
  if (own && fs.existsSync(own)) return fs.readFileSync(own, 'utf8');
  let text = fs.readFileSync(file, 'utf8');
  if (own && fs.existsSync(`${own}.patch.json`)) {
    text = text.replace(/\r\n/g, '\n');
    for (const [from, to] of JSON.parse(fs.readFileSync(`${own}.patch.json`, 'utf8'))) {
      if (text.split(from).length !== 2) throw new Error(`${rel}: expected exactly one match of ${from.slice(0, 80)}`);
      text = text.replace(from, () => to);
    }
  }
  return text;
}

/** import.meta.glob with literal patterns, as Vite expands it (eager only). */
function globs(text, file) {
  const extra = []; let n = 0;
  const out = text.replace(/import\.meta\.glob(?:<(?:[^<>]|<[^<>]*>|=>)*>)?\(\s*(\[[^\]]*\]|'[^']*')\s*,\s*(\{[^}]*\})\s*\)/g, (_, list, opts) => {
    const raw = /\?raw/.test(opts), only = /import:\s*'default'/.test(opts), items = [];
    for (const [, pattern] of list.matchAll(/'([^']+)'/g)) {
      const dir = path.dirname(file), parts = pattern.replace(/^\.\//, '').split('/'); let found = [''];
      for (const p of parts) {
        const re = new RegExp(`^${p.replace(/[.+^${}()|[\]\\]/g, '\\$&').replace(/\*/g, '[^/]*')}$`);
        found = found.flatMap((d) => p === '..' ? [`${d}../`] : fs.existsSync(path.join(dir, d)) && fs.statSync(path.join(dir, d)).isDirectory() ? fs.readdirSync(path.join(dir, d)).filter((x) => re.test(x)).map((x) => `${d}${x}/`) : []);
      }
      for (const f of found.map((x) => x.slice(0, -1))) if (fs.statSync(path.join(dir, f)).isFile()) {
        const id = `__glob${n++}`; extra.push(`import ${only || raw ? id : `* as ${id}`} from ${JSON.stringify(`${f.startsWith('.') ? '' : './'}${f}${raw ? '?raw' : ''}`)};`); items.push(`${JSON.stringify(f.startsWith('.') ? f : `./${f}`)}: ${id}`);
      }
    }
    return `({${items.join(', ')}})`;
  });
  return extra.join('\n') + (extra.length ? '\n' : '') + out;
}

const plugin = {
  name: 'nobody', setup(build) {
    build.onResolve({ filter: /\?(raw|kod)$/ }, (x) => ({ path: path.resolve(x.resolveDir, x.path.replace(/\?\w+$/, '')), namespace: x.path.endsWith('?raw') ? 'raw' : 'kod' }));
    // The page build of the original swaps in a faster twin of dikis.ts.
    build.onResolve({ filter: /^\.\/dikis\.ts$/ }, (x) => (slash(x.importer).endsWith('/cizici/cizici.ts') ? { path: path.join(src, 'sayfa', 'dikis.ts') } : null));
    build.onLoad({ filter: /.*/, namespace: 'raw' }, (x) => ({ contents: source(x.path).replace(/\r\n/g, '\n'), loader: 'text' }));
    build.onLoad({ filter: /.*/, namespace: 'kod' }, async (x) => { const r = await run({ entryPoints: [x.path], format: 'iife', write: false }); return { contents: r.outputFiles[0].text, loader: 'text' }; });
    build.onLoad({ filter: /\.ts$/ }, (x) => ({ contents: globs(source(x.path), x.path), loader: 'ts', resolveDir: path.dirname(x.path) }));
  },
};
const run = (o) => esbuild.build({ bundle: true, target: 'es2022', logLevel: 'error', define: { __ALET__: 'true' }, absWorkingDir: path.resolve('.'), tsconfigRaw: '{}', plugins: [plugin], minifySyntax: false, ...o });

if (mode === 'page') {
  fs.mkdirSync(a, { recursive: true });
  const r = await run({ entryPoints: [path.join(src, 'sayfa', 'ana.ts')], format: 'esm', outdir: path.resolve(a), write: false });
  for (const f of r.outputFiles) fs.writeFileSync(path.join(a, path.basename(f.path)), f.contents);
  fs.writeFileSync(path.join(a, 'index.html'), fs.readFileSync(path.join(root, 'index.html'), 'utf8').replace('</head>', '<link rel="stylesheet" href="ana.css"></head>').replace(/<script type="module"[^>]*><\/script>/, '<script type="module" src="ana.js"></script>'));
} else await run({ entryPoints: [path.resolve(a)], format: 'esm', platform: 'node', outfile: path.resolve(b), alias: { '@nobody': slash(src) } });
