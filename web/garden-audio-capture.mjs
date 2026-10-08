import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { createRequire } from 'node:module';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { dirname, isAbsolute, relative, resolve, sep } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const webRoot = dirname(fileURLToPath(import.meta.url));
const repoRoot = resolve(webRoot, '..');
const upstreamRoot = resolve(repoRoot, 'vendor', 'strudel');
const gardenRoot = resolve(repoRoot, 'android', 'app', 'src', 'main', 'assets', 'samples', 'garden');
const gardenManifestPath = resolve(gardenRoot, 'manifest.tsv');
const upstreamCommit = 'c57320a2dea420c319ef66ce9af3e2b7c46479ba';
const schemaVersion = 'skotel.strudel-garden-audio.v1';
const audioSourceHashes = {
  'packages/core/index.mjs': '925ea3bf312d7c9c654fa96863a28ade1a81735b3e74af65e66e47566bf3cebc',
  'packages/core/controls.mjs': '96220abb034a6b67c8de6e0b16993f85ab11cfe37a3d1dceab73550ecedb5fdf',
  'packages/core/cyclist.mjs': 'a800e83a056accc89fedc1f790ce17df30bbd6975a3cd2105011d2a73c133a74',
  'packages/core/clockworker.js': '1cc91792403ba99802b07cfdfb55f30f230d0e440460b30b22c322930c416c46',
  'packages/core/drawLine.mjs': '8aff738ab3681cee74ec8efb347bf138d12219573df4619832514d7bfe4dcd4c',
  'packages/core/euclid.mjs': '7aaaaf617f35bdbcf0e0ad4c506232975aa9ac07dfb978a898b07f2a78a1a396',
  'packages/core/evaluate.mjs': 'd331133dc1b4cfbab4029020b17c7b94daf5950df0cfbb08b6f4b09daae90b93',
  'packages/core/fraction.mjs': '7425286ce2ce685a1a0597ad0870375b30fb997611fa0bc792505c0e821c63c8',
  'packages/core/hap.mjs': '34fcd685f604b49a56dfa3570d15de383b2e4ffd38c93115168a3dbcb5ee527e',
  'packages/core/impure.mjs': 'e738c32ff89f905e81b4a51ade55af15de5f5c4385bdcb288d85586ac9ea8833',
  'packages/core/logger.mjs': '20cf848516ef8e9189d44fbcdbc7491b19de6258e37785d80880eab5e36fc8f5',
  'packages/core/neocyclist.mjs': 'c6cd1081729feb028d0427cdb72acc5a1ce6196586ef473b755f9fc9d185ca23',
  'packages/core/pattern.mjs': '8d4369889361092a12eb3eb2d4b9549a6d1a3ccad9a397cc995beaab2a11face',
  'packages/core/pick.mjs': '172956d0758d4a5b2820c9b9cd6454aa85353704d662c84e2e45737496bdcc4b',
  'packages/core/repl.mjs': '68e3ee57f7ffbcbd1e21bd73d2ce0d301c774233eccaffd81ae5e0573d7b873e',
  'packages/core/signal.mjs': 'e3064f60cbc169abf1924414d7816f5734fd158450b798b9060c8c3d4f77d8f4',
  'packages/core/speak.mjs': 'fba48289310a81763d6f5bfe101381438838de96a1b89fc3df59a2eea8c664c4',
  'packages/core/state.mjs': '38b7e225732910063c2c1d4c8edef618ecd3edbddce749064e9682a60cfc249a',
  'packages/core/schedulerState.mjs': '9e012d489eb0c97f66bc0f07ec871ebed0e1c8970f4ec312cbc99e1d23ba2b81',
  'packages/core/timespan.mjs': '1db61a87e85deae28b1cd9c292ae5818a89e054e54bdbc7b0541ffac86927791',
  'packages/core/ui.mjs': '5461a72fba66ef443c0240e3f10b9c9e93daa36c1abc46a8117186245393d2f2',
  'packages/core/util.mjs': '4948f166a811b79da351599df37a727e43c4126b59f4a8287a37b2031b0c1cd6',
  'packages/core/value.mjs': '183a9e1ff13ea768da7bd9e00f2abc41bbac0a92d03bd6bd1e98a604c52770d2',
  'packages/core/zyklus.mjs': '663b5defed847a3d61a64338981deb4b45b0b1cec91548ff1e4aa7b86e3893c8',
  'packages/mini/index.mjs': 'd9ca7f78b1c49fb8596af18bd39bd4457e0e8d2e2d66996ad753cbb113e03609',
  'packages/mini/mini.mjs': '087f58744f7a36f728a316b7ff2f96d4ceab16225dfbfb6816cc76117032c3c1',
  'packages/mini/krill-parser.js': '10a6e8e25ffd301561771c34da142c172fedb4c68d6141ed2d2fd0a65c804249',
  'packages/transpiler/index.mjs': '2c9873239a8ef1e6986b1f0dac44797b423be9fed4993a73687610da8e752180',
  'packages/transpiler/transpiler.mjs': '76529f3c4c38c496c617551400e7fdab31ab149e55b877c38cc1af82e55a2685',
  'packages/transpiler/plugin-kabelsalat.mjs': 'b84d14be3090ea3db84fcb42a6da191faa197af103d0edc071a5802a6d79d94c',
  'packages/transpiler/plugin-mini.mjs': '4f99275ba65f6a3f0611614bc4a813ca1bc363ed8f4c93fbcdf8bbc3549d7b53',
  'packages/transpiler/plugin-sample.mjs': '1407f358bf4ffc46f482ce853c1fdb5a0ee8934e5b53f790e71c376896d36de3',
  'packages/transpiler/plugin-widgets.mjs': '74b3993758135a8d8940d1a814d7a1b9dc9048ad1cb065dbec107f4862e0c6f6',
  'packages/draw/index.mjs': '7cb5bb62e233881d6758df4d7bd6f301507a6fb35dbf0c2e7976b0267e21a151',
  'packages/draw/animate.mjs': 'eca174c58eba7b91b8371808f9221dc2b2d436f30d87fda3d5d9e4b7d3597dd6',
  'packages/draw/color.mjs': '7848161ef72083942cb664e931b94abc1ad460f1c996ac2020cd3654fc82d697',
  'packages/draw/draw.mjs': '643e39198e9c7c2e3bd07bfc3fb4bc50009981c7bac7a86cf61db3fadf09086c',
  'packages/draw/pianoroll.mjs': 'e6d4903d7868d11f58b8bf3445c579e8e0d46d3ba5368a902a2ce3bb448b2304',
  'packages/draw/spiral.mjs': '3126943b0be0867cc8454bafb28cc7edc7302b0bc3f204b975cf40fac516d3ba',
  'packages/draw/pitchwheel.mjs': '0efe4aade74546d41044862c6a4e9c239b33df047a036e1f58496e287864913e',
  'packages/webaudio/index.mjs': 'a5b7cf49e3dc82160f0df93481dc830bd76cd3007d684a828e7f05f0ce1790d7',
  'packages/webaudio/webaudio.mjs': '109cfbb4ad693a9980a74fd10fc59e42e0d66c1783b8eea23bca030b9d62c6c0',
  'packages/webaudio/scope.mjs': '621154fb6babad98513dc6146154729b2152d212a1e2efed8dc644e0a5fef96d',
  'packages/webaudio/spectrum.mjs': '8c9981189cb72a9ea7c8368723bc32efdfb7f050dda4d009bbacdf0c14ad7e91',
  'packages/webaudio/supradough.mjs': '4d01000f195f045a13a5e3035b1e52401fde510d2f0c78b77fbd631471ade54d',
  'packages/superdough/index.mjs': '30ddf599dbceb98eb591344305a2abd8adf073a97178d55238af452ca2c3e3b3',
  'packages/superdough/superdough.mjs': '559fa6539117fc9193253551d3e5dc359978eb03c71485dbac33f7992186e6d7',
  'packages/superdough/sampler.mjs': 'b38afd3c4fb8ca27c1d961c3699ad8e105cd67127046887d20894ac692579ceb',
  'packages/superdough/helpers.mjs': 'f82ea87357a27ed1ca7b3aeedcdc6c532ca160e49edad9d4f50bf9f7df92c7de',
  'packages/superdough/synth.mjs': '266abf0776e87fda4b9aef7f352e85656a64722e5121b2a097973da96d8a3eb6',
  'packages/superdough/zzfx.mjs': '6884382407ec15d449ec43eff24cee3aae941e242c18675c3cd1ecdf9c7cf61a',
  'packages/superdough/logger.mjs': 'c91904bc41ae10ff7745ab93e04f700d7e20dd32919e7be66f5ee9cde4bb3bd6',
  'packages/superdough/modulators.mjs': '222710b522d3b53c270e3ed7df22b3aea062541197e0ac407fd0f4526a66b49e',
  'packages/superdough/dspworklet.mjs': 'b5f1b9907bba0a073f278f4eefa48e9ba66c80f3d75301c98df46863ed778cfe',
  'packages/superdough/audioContext.mjs': 'd3c36f46dad6223e40a87aaa5c95f3e82489327ed890e9ee7fa837d0ffccd33e',
  'packages/superdough/wavetable.mjs': '47dfd898031de98bca3bce8fd9cff2efd21397d15905f7fdaf0148dd34fd72bb',
  'packages/superdough/clockbridge.mjs': '1bdd540aff277aa0f4d53a3c47f6aeaa421f807c6c74b68ca8d85bdeb913aa8b',
  'packages/superdough/feedbackdelay.mjs': '21112b69da62018496cc853e937b6b4b54d1c338438abfe3be56ffa85d936b1d',
  'packages/superdough/reverb.mjs': '93d9c15bc17c0cc6ba7c4feb7390b8853740c5375a6852d9dc9fc1d4288c2a90',
  'packages/superdough/vowel.mjs': '0f0bd92fe9e2a707c966fa55af955064e234794eb9ed13dad93a6522b8e762df',
  'packages/superdough/util.mjs': '13e16881ab9b0e75ddae503411c03562c2d757a2fefc42400b2cfd77a7ea0b2d',
  'packages/superdough/worklets.mjs': '8cabbb86ed3b1cc24472f8b986fc681093d628f2ae1ab0e411074b2cab9675ef',
  'packages/superdough/nodePools.mjs': '3049f20e6bdabfc8587d8a4f56f7fadf0fd572b154dcb4c3242e28c3a64e5898',
  'packages/superdough/superdoughoutput.mjs': 'c2093819e1dc9ce4c46dcae3fbb74e5374d17fc694a6d2b3d4caed03a4139314',
  'packages/superdough/superdoughdata.mjs': 'fec2428c5d8fd7e85ea7cd881d3a152b70283d54ff92d834660c8b2747f9072c',
  'packages/superdough/noise.mjs': 'de220a1a16f06d81d374ed99dd040664872e7781fbf2febe67ab238d19e1ee02',
  'packages/superdough/zzfx_fork.mjs': 'f33a186ffa7dcf11d3ce195e96636dad7e10480eab8a8a56b5cb28cfeff11437',
  'packages/superdough/reverbGen.mjs': '391d19370ffc4e4fa59cabdca5826c615be3338af51991ad32d5d08956a50bf1',
  'packages/superdough/ola-processor.js': '5cb6d11111d281b2f72ee994df663d99d64a7086655acf0105b69c3384c7dafb',
  'packages/superdough/fft.js': 'd6195d77242db38d7eab2ab18dec909ea90b9556059a2cb636fc783296b078ba',
  'packages/supradough/index.mjs': 'f7f056bd4ad35ba5e2face0f923aedd1760b1b6a3ccff1696bea299dd92f6a17',
  'packages/supradough/dough-worklet.mjs': '442baac9b73ed65c1388d1d6084716728c6c636db185a621214075d7ab7828c1',
  'packages/supradough/dough.mjs': '0a897912bd22e37fe13afa68ff5bdca688dc4e8d57cd10f7452e637b229ae293',
  'packages/vite-plugin-bundle-audioworklet/package.json': '84ab67c7c2441de69bd6487bbf9a721523ecdbe8b42b41c8ce97fc0fedb9391b',
  'packages/vite-plugin-bundle-audioworklet/vite-plugin-bundle-audioworklet.js': '3d276ccaebcc890159eb8355e8f63d18dba71fd62035502a96c98cfcaef0e98f',
};

const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');
const encodePath = (path) => path.split('/').map(encodeURIComponent).join('/');
const toRepoPath = (path) => relative(repoRoot, path).split(sep).join('/');

async function pinnedSourceHashes() {
  const actual = {};
  for (const [path, expected] of Object.entries(audioSourceHashes)) {
    const digest = sha256(await readFile(resolve(upstreamRoot, path)));
    assert.equal(digest, expected, `pinned Strudel source hash mismatch: ${path}`);
    actual[path] = digest;
  }
  return actual;
}

async function gardenAssets() {
  const source = await readFile(gardenManifestPath, 'utf8');
  const lines = source.trimEnd().split(/\r?\n/);
  assert.equal(lines[0], 'SKOTEL-SAMPLE-MANIFEST\t1');
  const metadata = Object.fromEntries(lines.slice(1).filter((line) => !line.startsWith('entry\t')).map((line) => {
    const [key, value] = line.split('\t');
    return [key, value];
  }));
  const groups = { bd: [], sd: [], hh: [] };
  const byPath = new Map();

  for (const line of lines.slice(1).filter((entry) => entry.startsWith('entry\t'))) {
    const [, group, alias, indexText, path, bytesText, hash] = line.split('\t');
    assert.ok(Object.hasOwn(groups, alias), `unexpected Garden alias: ${alias}`);
    const index = Number(indexText);
    assert.equal(index, groups[alias].length, `${alias} manifest entries are not in index order`);
    const assetPath = resolve(gardenRoot, path);
    const fromGarden = relative(gardenRoot, assetPath);
    assert.ok(fromGarden && fromGarden !== '..' && !fromGarden.startsWith(`..${sep}`) && !isAbsolute(fromGarden));
    const bytes = await readFile(assetPath);
    assert.equal(bytes.byteLength, Number(bytesText), `${path} byte length mismatch`);
    assert.equal(sha256(bytes).toUpperCase(), hash, `${path} SHA-256 mismatch`);
    const asset = { group, alias, index, path, byteLength: bytes.byteLength, sha256: hash, bytes };
    groups[alias].push(asset);
    byPath.set(path, asset);
  }

  assert.deepEqual(Object.fromEntries(Object.entries(groups).map(([alias, entries]) => [alias, entries.length])), {
    bd: 10,
    sd: 4,
    hh: 4,
  });
  return { metadata, groups, byPath };
}

async function requestBytes(request, limit) {
  const chunks = [];
  let length = 0;
  for await (const chunk of request) {
    length += chunk.length;
    if (length > limit) throw new Error('request body too large');
    chunks.push(chunk);
  }
  return Buffer.concat(chunks, length);
}
function inspectWav(bytes, expected) {
  const invalid = (message) => {
    throw new Error(`invalid WAV: ${message}`);
  };
  if (bytes.length < 12 || bytes.toString('ascii', 0, 4) !== 'RIFF' || bytes.toString('ascii', 8, 12) !== 'WAVE') {
    invalid('missing RIFF/WAVE header');
  }
  if (bytes.readUInt32LE(4) + 8 !== bytes.length) invalid('RIFF size does not match uploaded bytes');

  let format;
  let dataLength;
  let offset = 12;
  while (offset < bytes.length) {
    if (offset + 8 > bytes.length) invalid('truncated chunk header');
    const id = bytes.toString('ascii', offset, offset + 4);
    const size = bytes.readUInt32LE(offset + 4);
    const start = offset + 8;
    const end = start + size;
    if (end > bytes.length) invalid(`truncated ${id} chunk`);
    if (id === 'fmt ') {
      if (format || size < 16) invalid('missing or malformed fmt chunk');
      format = {
        encoding: bytes.readUInt16LE(start),
        channels: bytes.readUInt16LE(start + 2),
        sampleRate: bytes.readUInt32LE(start + 4),
        byteRate: bytes.readUInt32LE(start + 8),
        blockAlign: bytes.readUInt16LE(start + 12),
        bitsPerSample: bytes.readUInt16LE(start + 14),
      };
    } else if (id === 'data') {
      if (dataLength !== undefined) invalid('duplicate data chunk');
      dataLength = size;
    }
    offset = end + (size & 1);
    if (offset > bytes.length) invalid(`missing ${id} chunk padding`);
  }
  if (!format || dataLength === undefined) invalid('missing fmt or data chunk');
  if (format.encoding !== 1) invalid(`expected PCM format, received ${format.encoding}`);
  if (format.channels !== 2) invalid(`expected 2 channels, received ${format.channels}`);
  if (format.sampleRate !== expected.sampleRate) invalid(`expected ${expected.sampleRate} Hz, received ${format.sampleRate} Hz`);
  if (!format.bitsPerSample || format.bitsPerSample % 8 !== 0) invalid('unsupported PCM bit depth');
  if (format.blockAlign !== format.channels * (format.bitsPerSample / 8)) invalid('invalid PCM block alignment');
  if (format.byteRate !== format.sampleRate * format.blockAlign) invalid('invalid PCM byte rate');
  if (!dataLength) invalid('empty data chunk');
  if (dataLength % format.blockAlign !== 0) invalid('data chunk does not contain whole PCM frames');
  const frameCount = dataLength / format.blockAlign;
  const expectedFrameCount = (expected.end - expected.begin) * expected.sampleRate / expected.cps;
  if (!Number.isSafeInteger(expectedFrameCount) || frameCount !== expectedFrameCount) {
    invalid(`expected ${expectedFrameCount} frames, received ${frameCount}`);
  }
  return {
    format: 'PCM',
    sampleRate: format.sampleRate,
    channels: format.channels,
    bitsPerSample: format.bitsPerSample,
    frameCount,
    durationSeconds: frameCount / format.sampleRate,
  };
}

function sendJson(response, status, value) {
  response.writeHead(status, { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' });
  response.end(JSON.stringify(value));
}

async function main() {
  const eventManifest = JSON.parse(await readFile(resolve(webRoot, 'fixtures', 'compatibility', 'manifest.json'), 'utf8'));
  assert.equal(eventManifest.provenance.upstream.commit, upstreamCommit, 'event fixture Strudel pin differs');
  assert.equal(eventManifest.provenance.upstream.checkout, 'vendor/strudel', 'event fixture checkout is not canonical');
  const sourceHashes = await pinnedSourceHashes();
  const garden = await gardenAssets();
  const sessionId = `${new Date().toISOString().replace(/[:.]/g, '-')}-${process.pid}`;
  const outputRoot = resolve(repoRoot, 'build', 'm2');
  const gardenSamples = Object.fromEntries(Object.entries(garden.groups).map(([alias, entries]) => [
    alias,
    entries.map(({ group, index, path, byteLength, sha256: hash }) => ({
      group,
      index,
      path,
      urlPath: `/__skotel/garden-assets/${encodePath(path)}`,
      byteLength,
      sha256: hash,
    })),
  ]));
  const t04Source = [
    '$: s("bd sd hh sd").bank("garden")',
    '$: sound("bd:1:0.25 sd:-1:0.3 hh:2:0.35 bd:0.5:0.4").bank("garden")',
    '$: s("bd sd").bank("garden").n("0.5 -1.5").gain(0.2)',
    '$: s("bd sd hh sd").speed("2 -1 0 0.5").gain(0.15)',
    '$: s("bd sd hh sd").note("C4 D3 60 C##").freq("440 220 880 660").speed("1 1 -1 0.5").unit("x c x x").begin("0 0.25 0.5 0.125").end("1 0.75 1 0.625").gain(0.15)',
    '$: s("bd sd").note("C##-2 G8").gain(0.1)',
  ].join('\n');

  const t05Source = [
    '$: s("bd ~ bd ~").bank("garden").loop(1).clip(4).cut(1)',
    '$: s("sd ~ ~ ~").bank("garden").loop(1).loopBegin(0.25).loopEnd(0.75).duration(1).attack(0.01).decay(0.05).sustain(0.6).release(0.08).cut(2).nudge(0.005)',
    '$: s("hh").bank("garden").splice(4, "0 1 2 3").gain(0.1)',
    '$: s("bd").bank("garden").loopAt(2).gain(0.08)',
  ].join('\n');
  const t04GardenSamples = {
    ...gardenSamples,
    ...Object.fromEntries(Object.entries(gardenSamples).map(([alias, entries]) => [`garden_${alias}`, entries])),
  };
  const configFor = async (caseId) => ({
    schemaVersion,
    caseId,
    sessionId,
    source: caseId === 't04' ? t04Source : caseId === 't05' ? t05Source : 's("bd sd hh sd")',
    cps: 1,
    begin: 0,
    end: 2,
    sampleRate: 48000,
    downloadName: caseId === 't04' ? 'garden-t04-reference' : caseId === 't05' ? 'garden-t05-reference' : 'garden-reference',
    samples: caseId === 't04' || caseId === 't05' ? t04GardenSamples : gardenSamples,
    provenance: {
      upstream: {
        name: 'Strudel',
        commit: upstreamCommit,
        checkout: 'vendor/strudel',
        sourceFiles: Object.keys(sourceHashes),
        sourceHashes,
        hashAlgorithm: 'sha256',
        hashScope: 'vendored modules used by the Vite capture route and its two audio-worklet bundles',
      },
      garden: {
        manifest: toRepoPath(gardenManifestPath),
        source: garden.metadata.source,
        version: garden.metadata.version,
        notice: await readFile(resolve(gardenRoot, 'NOTICE.txt'), 'utf8'),
        order: 'manifest.tsv entry order; bd 10, sd 4, hh 4',
      },
      renderer: 'packages/webaudio/webaudio.mjs:renderPatternAudio',
      sampler: 'packages/superdough/sampler.mjs:samples,loadBuffer,getCommonSampleInfo',
    },
  });

  const pinnedRequire = createRequire(resolve(upstreamRoot, 'packages', 'superdough', 'package.json'));
  let viteEntry;
  let audioWorkletPluginEntry;
  try {
    viteEntry = pinnedRequire.resolve('vite');
    audioWorkletPluginEntry = pinnedRequire.resolve('vite-plugin-bundle-audioworklet');
  } catch (error) {
    throw new Error(
      `Pinned Strudel browser dependencies are not installed. Run "pnpm --dir vendor/strudel install --frozen-lockfile --ignore-scripts"; ${error.message}`,
    );
  }
  const viteModule = await import(pathToFileURL(viteEntry).href);
  const audioWorkletPlugin = (await import(pathToFileURL(audioWorkletPluginEntry).href)).default;
  const strudelPackages = new Set(['core', 'draw', 'mini', 'transpiler', 'webaudio']);
  const upstreamResolver = {
    name: 'skotel-pinned-strudel-source',
    enforce: 'pre',
    resolveId(source) {
      const match = /^@strudel\/([^/]+)(?:\/(.*))?$/.exec(source);
      if (match && strudelPackages.has(match[1])) {
        return resolve(upstreamRoot, 'packages', match[1], match[2] || 'index.mjs');
      }
      for (const name of ['superdough', 'supradough']) {
        if (source === name || source.startsWith(`${name}/`)) {
          const subpath = source.slice(name.length).replace(/^\//, '');
          return resolve(upstreamRoot, 'packages', name, subpath || 'index.mjs');
        }
      }
      return null;
    },
  };
  const captureDirectory = (request) => {
    const id = request.headers['x-skotel-capture-id'];
    if (typeof id !== 'string' || !/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(id)) {
      return null;
    }
    const requestedCase = request.headers['x-skotel-case'];
    const caseId = requestedCase === 't04' || requestedCase === 't05' ? requestedCase : 't03';
    return { id, caseId, path: resolve(outputRoot, caseId, 'garden-audio', id) };
  };
  const captureApi = {
    name: 'skotel-garden-capture-api',
    configureServer(server) {
      server.middlewares.use((request, response, next) => {
        void (async () => {
          const url = new URL(request.url ?? '/', 'http://127.0.0.1');
          if (request.method === 'GET' && url.pathname === '/__skotel/garden-config') {
            const requestedCase = url.searchParams.get('case');
            const caseId = requestedCase === 't04' || requestedCase === 't05' ? requestedCase : 't03';
            return sendJson(response, 200, await configFor(caseId));
          }
          if (request.method === 'GET' && url.pathname.startsWith('/__skotel/garden-assets/')) {
            const path = decodeURIComponent(url.pathname.slice('/__skotel/garden-assets/'.length));
            const asset = garden.byPath.get(path);
            if (!asset) return sendJson(response, 404, { error: 'Garden asset not in manifest' });
            response.writeHead(200, { 'content-type': 'audio/wav', 'content-length': asset.bytes.length, 'cache-control': 'no-store' });
            response.end(asset.bytes);
            return;
          }
          if (request.method === 'POST' && url.pathname === '/__skotel/capture-audio') {
            const capture = captureDirectory(request);
            if (!capture) return sendJson(response, 400, { error: 'missing or invalid capture ID' });
            const bytes = await requestBytes(request, 32 * 1024 * 1024);
            const config = await configFor(capture.caseId);
            let audio;
            try {
              audio = inspectWav(bytes, config);
            } catch (error) {
              return sendJson(response, 400, { error: error instanceof Error ? error.message : String(error) });
            }
            await mkdir(capture.path, { recursive: true });
            const filePath = resolve(
              capture.path,
              capture.caseId === 't04'
                ? 'garden-t04-strudel-reference.wav'
                : capture.caseId === 't05'
                  ? 'garden-t05-strudel-reference.wav'
                  : 'garden-strudel-reference.wav',
            );
            await writeFile(filePath, bytes);
            return sendJson(response, 200, {
              file: toRepoPath(filePath),
              byteLength: bytes.length,
              sha256: sha256(bytes),
              audio,
            });
          }
          if (request.method === 'POST' && url.pathname === '/__skotel/capture-report') {
            const capture = captureDirectory(request);
            if (!capture) return sendJson(response, 400, { error: 'missing or invalid capture ID' });
            const report = JSON.parse((await requestBytes(request, 2 * 1024 * 1024)).toString('utf8'));
            assert.equal(report.schemaVersion, schemaVersion);
            assert.equal(report.input?.caseId, capture.caseId);
            await mkdir(capture.path, { recursive: true });
            const reportPath = resolve(capture.path, 'garden-audio-capture.json');
            report.captureSession = {
              id: capture.id,
              caseId: capture.caseId,
              serverSessionId: sessionId,
              recordedAtServerUtc: new Date().toISOString(),
              outputDirectory: toRepoPath(capture.path),
            };
            await writeFile(reportPath, `${JSON.stringify(report, null, 2)}\n`, 'utf8');
            return sendJson(response, 200, { reportPath: toRepoPath(reportPath) });
          }
          return next();
        })().catch((error) => {
          if (response.headersSent) return response.end();
          sendJson(response, error.message === 'request body too large' ? 413 : 500, { error: error.message });
        });
      });
    },
  };

  const server = await viteModule.createServer({
    configFile: false,
    root: webRoot,
    clearScreen: false,
    logLevel: 'warn',
    plugins: [upstreamResolver, audioWorkletPlugin(), captureApi],
    server: {
      host: '127.0.0.1',
      port: 4177,
      strictPort: false,
      fs: { allow: [repoRoot] },
    },
  });
  await server.listen();
  const address = server.httpServer.address();
  console.log(`Garden audio capture ready: http://127.0.0.1:${address.port}/garden-audio-capture.html`);
  console.log(`Capture output: ${toRepoPath(outputRoot)}`);
}

main().catch((error) => {
  console.error(`Garden audio capture server failed: ${error instanceof Error ? error.message : String(error)}`);
  process.exitCode = 1;
});
