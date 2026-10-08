import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { dirname, isAbsolute, relative, resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import * as esbuild from 'esbuild';

const webRoot = dirname(fileURLToPath(import.meta.url));
const repoRoot = resolve(webRoot, '..');
const manifestPath = resolve(webRoot, 'fixtures', 'compatibility', 'manifest.json');
const defaultOutputPath = 'build/m1/reference/capture.json';
const upstreamRoot = resolve(repoRoot, 'vendor', 'strudel');
const upstreamCommit = 'c57320a2dea420c319ef66ce9af3e2b7c46479ba';
const runnerVersion = '0.1.0';

const upstreamPackages = ['core', 'edo', 'mini', 'tonal', 'transpiler', 'xen'];
const upstreamEntry = `
import * as core from '@strudel/core';
import * as edo from '@strudel/edo';
import * as mini from '@strudel/mini';
import * as tonal from '@strudel/tonal';
import * as transpilerModule from '@strudel/transpiler';
import * as xen from '@strudel/xen';

const { evalScope, getCps, getIsStarted, getTime, repl, setCpsFunc, setIsStarted, setTime } = core;
const scopeModules = [core, edo, mini, tonal, xen];
await evalScope(...scopeModules);

const noTimer = () => 0;
const noOp = () => {};

export async function captureCase(input) {
  const schedulerInput = input.scheduler;
  let scheduler;
  const installCaseState = () => {
    // repl.evaluate resets setTime immediately before this hook. Install the
    // public scheduler state here so user code reads the case state during eval.
    setTime(() => schedulerInput.timeCycles);
    setCpsFunc(() => scheduler.scheduler.cps);
    setIsStarted(schedulerInput.started);
  };
  scheduler = repl({
    defaultOutput: noOp,
    getTime: () => 0,
    transpiler: transpilerModule.transpiler,
    onEvalError: (error) => {
      throw error;
    },
    beforeEval: installCaseState,
    setInterval: noTimer,
    clearInterval: noOp,
  });

  scheduler.scheduler.setCps(schedulerInput.cps);
  const pattern = await scheduler.evaluate(input.source, false);
  if (!pattern || typeof pattern.queryArc !== 'function') {
    throw new Error('upstream source did not evaluate to a queryable pattern');
  }

  const result = {
    schedulerState: {
      cps: getCps(),
      timeCycles: getTime(),
      started: getIsStarted(),
    },
    queries: input.queries.map((window) => ({
      window,
      haps: pattern.queryArc(window.begin, window.end, {
        _cps: scheduler.scheduler.cps,
        cyclist: 'cyclist',
      }),
    })),
  };

  scheduler.stop();
  return result;
}
`;

const strudelResolver = {
  name: 'skotel-pinned-strudel-reference',
  setup(build) {
    for (const packageName of upstreamPackages) {
      const importName = `@strudel/${packageName}`;
      build.onResolve({ filter: new RegExp(`^${importName.replace('/', '\\/')}(?:/.*)?$`) }, (args) => {
        const subpath = args.path.slice(importName.length).replace(/^\//, '');
        return {
          path: resolve(upstreamRoot, 'packages', packageName, subpath || 'index.mjs'),
        };
      });
    }
  },
};

function fractionValue(value) {
  return typeof value?.toFraction === 'function' && typeof value?.compare === 'function' && 'n' in value && 'd' in value
    ? { $type: 'Fraction', value: value.toFraction() }
    : undefined;
}

function serializeRaw(value, seen = new Set()) {
  if (value === null || typeof value === 'string' || typeof value === 'boolean') return value;
  if (typeof value === 'number') {
    if (Number.isFinite(value)) return value;
    return { $type: 'number', value: String(value) };
  }
  if (typeof value === 'undefined') return { $type: 'undefined' };
  if (typeof value === 'bigint') return { $type: 'bigint', value: String(value) };
  if (typeof value === 'function') return { $type: 'function', name: value.name || '' };

  const fraction = fractionValue(value);
  if (fraction) return fraction;
  if (seen.has(value)) return { $type: 'cycle' };
  seen.add(value);

  let result;
  if (Array.isArray(value)) {
    result = value.map((item) => serializeRaw(item, seen));
  } else if (value instanceof Map) {
    result = { $type: 'Map', entries: [...value].map(([key, item]) => [serializeRaw(key, seen), serializeRaw(item, seen)]) };
  } else if (value instanceof Set) {
    result = { $type: 'Set', values: [...value].map((item) => serializeRaw(item, seen)) };
  } else {
    result = {};
    for (const key of Object.keys(value)) result[key] = serializeRaw(value[key], seen);
  }

  seen.delete(value);
  return result;
}

function serializeSpan(span) {
  return span ? { begin: serializeRaw(span.begin), end: serializeRaw(span.end) } : null;
}

function serializeHap(hap) {
  assert.equal(typeof hap?.hasOnset, 'function', 'upstream query returned a non-Hap value');
  return {
    rawType: hap.constructor?.name || 'Hap',
    whole: serializeSpan(hap.whole),
    part: serializeSpan(hap.part),
    value: serializeRaw(hap.value),
    context: serializeRaw(hap.context),
    stateful: Boolean(hap.stateful),
    hasOnset: hap.hasOnset(),
  };
}

async function loadManifest() {
  const manifest = JSON.parse(await readFile(manifestPath, 'utf8'));
  assert.equal(manifest.provenance.upstream.commit, upstreamCommit, 'manifest upstream commit is stale');
  assert.equal(manifest.provenance.upstream.hashAlgorithm, 'sha256');
  assert.equal(manifest.provenance.runner.path, 'web/reference.mjs');
  const sourceHashes = manifest.provenance.upstream.sourceHashes;
  assert.ok(sourceHashes && typeof sourceHashes === 'object', 'manifest must contain source hashes');
  assert.deepEqual(
    [...manifest.provenance.upstream.sourceFiles].sort(),
    Object.keys(sourceHashes).sort(),
    'manifest Strudel source list and hash map must match',
  );
  assert.ok(Array.isArray(manifest.cases) && manifest.cases.length > 0, 'manifest must contain cases');
  for (const testCase of manifest.cases) {
    assert.match(testCase.id, /^REF-/);
    assert.equal(typeof testCase.source, 'string');
    assert.ok(Number.isFinite(testCase.scheduler.cps) && testCase.scheduler.cps > 0);
    assert.ok(Number.isFinite(testCase.scheduler.timeCycles));
    assert.equal(typeof testCase.scheduler.started, 'boolean');
    assert.ok(testCase.queries.length > 0);
    for (const window of testCase.queries) {
      assert.ok(Number.isFinite(window.begin) && Number.isFinite(window.end));
      assert.ok(window.end >= window.begin, `${testCase.id} has an invalid query window`);
    }
  }
  return manifest;
}

async function verifySourceClosure(metafile, manifest) {
  const actualFiles = Object.keys(metafile.inputs)
    .map((input) => resolve(input))
    .filter((path) => {
      const fromUpstream = relative(upstreamRoot, path);
      return fromUpstream && fromUpstream !== '..' && !fromUpstream.startsWith(`..${sep}`) && !isAbsolute(fromUpstream);
    })
    .map((path) => relative(upstreamRoot, path).split(sep).join('/'))
    .filter((path) => path.startsWith('packages/'))
    .sort();
  const sourceHashes = manifest.provenance.upstream.sourceHashes;
  const unlistedFiles = actualFiles.filter((path) => !Object.hasOwn(sourceHashes, path));
  assert.deepEqual(unlistedFiles, [], 'esbuild bundled unlisted Strudel source inputs');
  const actualHashes = Object.fromEntries(
    await Promise.all(actualFiles.map(async (path) => {
      const bytes = await readFile(resolve(upstreamRoot, path));
      return [path, createHash('sha256').update(bytes).digest('hex')];
    })),
  );
  const expectedHashes = Object.fromEntries(actualFiles.map((path) => [path, sourceHashes[path]]));
  assert.deepEqual(actualHashes, expectedHashes, 'bundled Strudel source hash mismatch');
}

async function loadOracle(manifest) {
  const result = await esbuild.build({
    stdin: {
      contents: upstreamEntry,
      sourcefile: 'skotel-pinned-strudel-reference-entry.mjs',
      resolveDir: webRoot,
      loader: 'js',
    },
    bundle: true,
    format: 'esm',
    platform: 'node',
    target: 'node18',
    plugins: [strudelResolver],
    nodePaths: [resolve(webRoot, 'node_modules')],
    mainFields: ['module', 'main'],
    resolveExtensions: ['.mjs', '.js', '.json'],
    metafile: true,
    write: false,
    logLevel: 'silent',
  });
  await verifySourceClosure(result.metafile, manifest);
  const bundle = result.outputFiles?.[0]?.text;
  assert.ok(bundle, 'esbuild did not produce the pinned upstream oracle');
  return import(`data:text/javascript;base64,${Buffer.from(bundle).toString('base64')}`);
}

async function capture(manifest, outputRelativePath) {
  const oracle = await loadOracle(manifest);
  const cases = [];
  const capturedAtUtc = new Date().toISOString();
  const captureIdentity = {
    capturedAtUtc,
    node: process.version,
    esbuild: esbuild.version,
    sourceHashAlgorithm: manifest.provenance.upstream.hashAlgorithm,
  };
  for (const testCase of manifest.cases) {
    let captured;
    try {
      captured = await oracle.captureCase(testCase);
    } catch (error) {
      throw new Error(`${testCase.id}: ${error instanceof Error ? error.message : String(error)}`);
    }
    if (testCase.stateProbe) {
      const probe = captured.queries.flatMap(({ haps }) => haps).find((hap) => hap.hasOnset())?.value;
      assert.deepEqual(
        probe,
        {
          cps: captured.schedulerState.cps,
          timeCycles: captured.schedulerState.timeCycles,
          started: captured.schedulerState.started,
        },
        `${testCase.id}: user code did not read the installed public scheduler state`,
      );
    }
    cases.push({
      id: testCase.id,
      family: testCase.family,
      input: {
        source: testCase.source,
        scheduler: testCase.scheduler,
        queries: testCase.queries,
        ...(testCase.stateProbe ? { stateProbe: true } : {}),
      },
      provenance: {
        sourceSymbols: testCase.sourceSymbols,
        sourceRoot: manifest.provenance.upstream.checkout,
      },
      schedulerState: captured.schedulerState,
      queries: captured.queries.map(({ window, haps }) => ({
        window,
        rawHaps: haps.map(serializeHap),
      })),
    });
  }

  return {
    schemaVersion: manifest.schemaVersion,
    coverage: manifest.coverage,
    provenance: {
      ...manifest.provenance,
      captureIdentity,
    },
    capture: {
      capturedAt: capturedAtUtc,
      capturedAtUtc,
      runner: {
        name: 'Skotel pinned Strudel reference capture',
        version: runnerVersion,
        node: process.version,
        esbuild: esbuild.version,
        platform: process.platform,
        command: ['node', relative(repoRoot, process.argv[1]).split(sep).join('/'), ...process.argv.slice(2)].join(' '),
      },
      output: outputRelativePath,
      mode: 'capture-only',
    },
    cases,
  };
}

async function quietUpstream(task) {
  const original = {
    error: console.error,
    log: console.log,
    warn: console.warn,
  };
  console.error = () => {};
  console.log = () => {};
  console.warn = () => {};
  try {
    return await task();
  } finally {
    console.error = original.error;
    console.log = original.log;
    console.warn = original.warn;
  }
}

function resolveBuildOutput(outputRelativePath) {
  const outputPath = resolve(repoRoot, outputRelativePath);
  const fromBuild = relative(resolve(repoRoot, 'build'), outputPath);
  if (!fromBuild || fromBuild === '..' || fromBuild.startsWith(`..${sep}`) || isAbsolute(fromBuild)) {
    throw new Error('reference capture output must stay under repo build/');
  }
  return outputPath;
}

function usage() {
  console.error('Usage: node web/reference.mjs --capture [--output build-relative-path]');
}

const args = process.argv.slice(2);
const outputRelativePath = args.length === 3 ? args[2] : defaultOutputPath;
if (
  args[0] !== '--capture'
  || (args.length !== 1 && (args.length !== 3 || args[1] !== '--output'))
) {
  usage();
  process.exitCode = 2;
} else {
  try {
    const manifest = await loadManifest();
    const result = await quietUpstream(() => capture(manifest, outputRelativePath));
    const outputPath = resolveBuildOutput(outputRelativePath);
    await mkdir(dirname(outputPath), { recursive: true });
    await writeFile(outputPath, `${JSON.stringify(result, null, 2)}\n`, 'utf8');
    console.log(JSON.stringify({
      ok: true,
      mode: result.capture.mode,
      cases: result.cases.length,
      queryWindows: result.cases.reduce((count, testCase) => count + testCase.queries.length, 0),
      output: outputRelativePath,
      upstreamCommit,
      node: process.version,
      esbuild: esbuild.version,
    }));
  } catch (error) {
    console.error(`reference capture failed: ${error instanceof Error ? error.message : String(error)}`);
    process.exitCode = 1;
  }
}

