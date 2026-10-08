import { build } from 'esbuild';
import { copyFileSync, mkdirSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const webRoot = dirname(fileURLToPath(import.meta.url));
const repoRoot = resolve(webRoot, '..');
const vendorRoot = resolve(repoRoot, 'vendor', 'strudel');
const distRoot = resolve(webRoot, 'dist');

const strudelPackages = ['core', 'edo', 'mini', 'tonal', 'transpiler', 'xen', 'draw'];
const docCatalog = resolve(webRoot, 'src', 'strudel-doc.json');
const strudelSource = {
  name: 'skotel-strudel-source',
  setup(build) {
    for (const name of strudelPackages) {
      const packageName = `@strudel/${name}`;
      build.onResolve({ filter: new RegExp(`^${packageName.replace('/', '\/')}(?:\/.*)?$`) }, (args) => {
        const subpath = args.path.slice(packageName.length).replace(/^\//, '');
        return { path: resolve(vendorRoot, 'packages', name, subpath || 'index.mjs') };
      });
    }
    build.onResolve({ filter: /^\.\.\/\.\.\/doc\.json$/ }, () => ({ path: docCatalog }));
  },
};

const runtimeBanner = `
globalThis.process = globalThis.process || { env: {} };
globalThis.process.env = globalThis.process.env || {};
globalThis.console = globalThis.console || {};
if (typeof globalThis.console.log !== 'function') globalThis.console.log = function () {};
if (typeof globalThis.console.warn !== 'function') globalThis.console.warn = function () {};
if (typeof globalThis.console.error !== 'function') globalThis.console.error = function () {};
if (typeof globalThis.console.assert !== 'function') globalThis.console.assert = function () {};
globalThis.performance = globalThis.performance || {};
if (typeof globalThis.performance.now !== 'function') globalThis.performance.now = () => Date.now();
`;

mkdirSync(distRoot, { recursive: true });

await build({
  entryPoints: [resolve(webRoot, 'src', 'runtime-entry.mjs')],
  outfile: resolve(distRoot, 'runtime.js'),
  bundle: true,
  format: 'iife',
  platform: 'neutral',
  target: 'es2020',
  plugins: [strudelSource],
  nodePaths: [resolve(webRoot, 'node_modules')],
  mainFields: ['module', 'main'],
  resolveExtensions: ['.mjs', '.js', '.json'],
  banner: { js: runtimeBanner },
  logLevel: 'info',
});

await build({
  entryPoints: [resolve(webRoot, 'src', 'editor-entry.mjs')],
  outfile: resolve(distRoot, 'editor.js'),
  bundle: true,
  format: 'iife',
  platform: 'browser',
  target: 'es2020',
  plugins: [strudelSource],
  nodePaths: [resolve(webRoot, 'node_modules')],
  mainFields: ['module', 'main'],
  resolveExtensions: ['.mjs', '.js', '.json'],
  logLevel: 'info',
});

copyFileSync(resolve(webRoot, 'src', 'index.html'), resolve(distRoot, 'index.html'));
copyFileSync(resolve(webRoot, 'src', 'editor.css'), resolve(distRoot, 'editor.css'));
