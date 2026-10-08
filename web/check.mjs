import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import vm from 'node:vm';

const runtime = await readFile(new URL('./dist/runtime.js', import.meta.url), 'utf8');
const indexHtml = await readFile(new URL('./dist/index.html', import.meta.url), 'utf8');
const referenceSnapshot = JSON.parse(await readFile(new URL('./fixtures/compatibility/reference.json', import.meta.url), 'utf8'));
assert.match(indexHtml, /editor\.js/);
assert.doesNotMatch(indexHtml, /runtime\.js/, 'the WebView editor must leave evaluation to Android');
const embeddedConsole = { log() {} };
const context = vm.createContext({
  console: embeddedConsole,
  Date,
  Math,
  JSON,
  Number,
  String,
  Boolean,
  Object,
  Array,
  Map,
  Set,
  WeakMap,
  WeakSet,
  Error,
  TypeError,
  RangeError,
  Promise,
});
const sampleSourceVersion = 'e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13';
const sampleGithubReference = `github:mot4i/garden/${sampleSourceVersion}/strudel.json`;
const sampleBase = `https://raw.githubusercontent.com/mot4i/garden/${sampleSourceVersion}/`;
const sampleAliasMapReference = 'https://strudel.b-cdn.net/tidal-drum-machines-alias.json';
const sampleCatalogPaths = [
  'garden_bd/kick01.wav',
  'garden_bd/kick02.wav',
  'garden_bd/kick03.wav',
];
const samplePreparations = [];
context.__skotelSampleCatalog = {
  maps: {
    [sampleGithubReference]: {
      _base: sampleBase,
      garden_bd: sampleCatalogPaths,
      garden_pitch: {
        C3: sampleCatalogPaths,
        E3: ['garden_bd/kick04.wav'],
      },
    },
    [`${sampleBase}strudel.json`]: {
      _base: sampleBase,
      garden_bd: sampleCatalogPaths,
    },
  },
  aliasMaps: {
    [sampleAliasMapReference]: { garden: 'kit' },
  },
  assetByUrl: Object.fromEntries(sampleCatalogPaths.map((path, variant) => [
    `${sampleBase}${path}`,
    { nativeAlias: 'garden_bd', variant, pitchKey: '', durationSeconds: 0.25 + variant * 0.125 },
  ]).concat([
    [`${sampleBase}garden_bd/kick04.wav`, {
      nativeAlias: 'garden_bd', variant: 0, pitchKey: 'E3', durationSeconds: 0.5,
    }],
  ])),
};
context.__skotelPrepareSample = (nativeAlias, variant, pitchKey) => {
  samplePreparations.push([nativeAlias, variant, pitchKey]);
  return { durationSeconds: nativeAlias === 'garden_bd' ? (pitchKey === 'E3' ? 0.5 : 0.25 + variant * 0.125) : 0 };
};
vm.runInContext(runtime, context, { filename: 'dist/runtime.js' });

const skotel = context.skotel;
assert.equal(typeof skotel?.update, 'function');
assert.equal(typeof skotel?.query, 'function');
assert.equal(skotel?.setState, undefined, 'scheduler state must stay behind the native bridge');
assert.equal(typeof context.__skotelSetState, 'function');
const stateHookDescriptor = Object.getOwnPropertyDescriptor(context, '__skotelSetState');
assert.equal(stateHookDescriptor?.writable, false);
assert.equal(stateHookDescriptor?.configurable, false);

const applicableReferenceIds = [
  'REF-01',
  'REF-01-mini-entrypoints',
  'REF-02',
  'REF-03-cps',
  'REF-03-cpm',
  'REF-03-inherit',
  'REF-03-state',
  'REF-04',
  'REF-05',
  'REF-06',
  'REF-07',
  'REF-08-garden',
];
const baselineReferenceCases = referenceSnapshot.cases.filter(({ id }) => applicableReferenceIds.includes(id));
assert.deepEqual(
  baselineReferenceCases.map(({ id }) => id),
  applicableReferenceIds,
  'deterministic M1/T03 reference corpus set changed',
);
const compatibilityManifest = JSON.parse(
  await readFile(new URL('./fixtures/compatibility/manifest.json', import.meta.url), 'utf8'),
);
const t04ReferenceSnapshot = JSON.parse(
  await readFile(new URL('./fixtures/compatibility/reference-t04.json', import.meta.url), 'utf8'),
);
assert.equal(
  t04ReferenceSnapshot.provenance.upstreamCommit,
  referenceSnapshot.provenance.upstream.commit,
  'T04 reference snapshot Strudel commit differs',
);
assert.equal(t04ReferenceSnapshot.provenance.checkout, 'vendor/strudel');
assert.equal(t04ReferenceSnapshot.provenance.sourceHashAlgorithm, 'sha256');
for (const [path, expectedHash] of Object.entries(t04ReferenceSnapshot.provenance.sourceHashes)) {
  assert.equal(referenceSnapshot.provenance.upstream.sourceHashes[path], expectedHash, `T04 reference source hash changed: ${path}`);
}
const t04ReferenceIds = ['REF-09-garden-selection', 'REF-10-garden-playback-controls'];
assert.deepEqual(t04ReferenceSnapshot.cases.map(({ id }) => id), t04ReferenceIds, 'T04 reference case set changed');
const t04ManifestCases = compatibilityManifest.cases.filter(({ id }) => t04ReferenceIds.includes(id));
assert.deepEqual(t04ManifestCases.map(({ id }) => id), t04ReferenceIds, 'T04 manifest case set changed');
for (const [index, referenceCase] of t04ReferenceSnapshot.cases.entries()) {
  const manifestCase = t04ManifestCases[index];
  assert.deepEqual(referenceCase.input.source, manifestCase.source, `${referenceCase.id} source changed`);
  assert.deepEqual(referenceCase.input.scheduler, manifestCase.scheduler, `${referenceCase.id} scheduler changed`);
  assert.deepEqual(referenceCase.input.queries, manifestCase.queries, `${referenceCase.id} query windows changed`);
}
const referenceCases = [...baselineReferenceCases, ...t04ReferenceSnapshot.cases];

function fractionNumber(value) {
  if (value?.$type !== 'Fraction') return value;
  const [numerator, denominator = '1'] = String(value.value).split('/');
  const result = Number(numerator) / Number(denominator);
  assert.ok(Number.isFinite(result), `invalid reference fraction ${value.value}`);
  return result;
}

function referenceEvent(rawHap) {
  const whole = rawHap.whole ?? rawHap.part;
  return {
    begin: fractionNumber(rawHap.part.begin),
    end: fractionNumber(rawHap.part.end),
    wholeBegin: fractionNumber(whole.begin),
    wholeEnd: fractionNumber(whole.end),
    value: rawHap.value,
    ...(rawHap.context?.locations?.length ? { locations: rawHap.context.locations } : {}),
  };
}

function jsonClone(value) {
  return JSON.parse(JSON.stringify(value));
}

function compareCorpus(label, actual, expected) {
  try {
    assert.deepEqual(actual, expected);
  } catch (error) {
    throw new Error(`${label}: ${error instanceof Error ? error.message : String(error)}`);
  }
}

async function compareReferenceCase(testCase, generation) {
  const inputState = testCase.input.scheduler;
  const expectedState = testCase.schedulerState;
  context.__skotelSetState({
    cycle: inputState.timeCycles,
    cps: inputState.cps,
    started: inputState.started,
    generation,
  });
  const updateResult = await skotel.update(testCase.input.source);
  compareCorpus(`${testCase.id} update`, jsonClone(updateResult), { ok: true, cps: expectedState.cps });
  compareCorpus(`${testCase.id} scheduler state`, jsonClone({
    cps: context.getCps(),
    timeCycles: context.getTime(),
    started: context.getIsStarted(),
  }), expectedState);

  const actualQueries = testCase.input.queries.map(({ begin, end }) => jsonClone(skotel.query(begin, end)));
  const expectedQueries = testCase.queries.map((query) => (
    query.rawHaps
      ? query.rawHaps.filter((hap) => hap.hasOnset).map(referenceEvent)
      : query.events
  ));
  const comparableQueries = testCase.queries.some(({ events }) => Array.isArray(events))
    ? actualQueries.map((events) => events.map((event) => {
        const comparable = { ...event };
        delete comparable.locations;
        return comparable;
      }))
    : actualQueries;
  compareCorpus(`${testCase.id} events`, comparableQueries, expectedQueries);
  return { actualQueries, expectedQueries };
}


const defaultUpdate = await skotel.update('note("c4")');
assert.equal(defaultUpdate.ok, true);
assert.equal(defaultUpdate.cps, 0.5, 'default cps should be 0.5');
assert.equal(context.getTime(), 0, 'initial scheduler cycle should be zero');
assert.equal(context.getCps(), 0.5, 'initial scheduler cps should be 0.5');
assert.equal(context.getIsStarted(), false, 'initial scheduler should be stopped');

context.__skotelSetState({ cycle: 3.25, cps: 2, started: false, generation: 7 });
assert.equal(context.getTime(), 3.25, 'scheduler time should use the native cycle');
assert.equal(context.getCps(), 2, 'scheduler cps should use the native snapshot');
assert.equal(context.getIsStarted(), false, 'paused scheduler should report not started');
const inherited = await skotel.update('note(getTime() === 3.25 && getCps() === 2 && !getIsStarted() ? "c4" : "h4")');
assert.equal(inherited.ok, true);
assert.equal(inherited.cps, 2, 'omitted tempo should inherit native cps');
assert.equal(skotel.query(3.25, 4.25)[0].value.note, 'c4');

context.__skotelSetState({ cycle: 3.25, cps: 2, started: true, generation: 8 });
assert.equal(context.getIsStarted(), true, 'started scheduler should report started');
const queryClock = await skotel.update(
  'const anchor = getTime(); note("c4").gain(ref(() => getTime() < anchor + 1.5 ? 0.15 : 0)).s("sine")',
);
assert.equal(queryClock.ok, true);
assert.ok(
  skotel.query(3.25, 5.25).every((event) => event.value.gain === 0.15),
  'query lookahead must not replace the current scheduler cycle',
);
const helperWrite = await skotel.update('setTime(() => 99); setCpsFunc(() => 99); note("c4")');
assert.equal(helperWrite.ok, true, 'evaluation may write upstream scheduler helpers');
assert.equal(context.getTime(), 99);
assert.equal(context.getCps(), 99);
context.__skotelSetState({ cycle: 4.5, cps: 3, started: true, generation: 9 });
const repairedQuery = skotel.query(0, 1);
assert.equal(context.getTime(), 4.5, 'host snapshot must restore scheduler time before query');
assert.equal(context.getCps(), 3, 'host snapshot must restore scheduler cps before query');
assert.equal(repairedQuery[0].value.note, 'c4');

const source = 'setcps(1); note("c4 [e4 g4] a4").fast(2).transpose(12)';
const first = await skotel.update(source);
assert.equal(first.ok, true);
assert.equal(first.cps, 1);
const hostQuery = skotel.query(0, 1);
assert.equal(hostQuery.length, 8, 'mini notation and fast transformation should produce eight onsets');
assert.equal(typeof hostQuery[0].value.note, 'string');
assert.notEqual(hostQuery[0].value.note.toLowerCase(), 'c4', 'transpose transformation should affect note values');
assert.equal(hostQuery[0].begin, 0);
assert.equal(hostQuery[0].wholeBegin, 0);
assert.equal(typeof hostQuery[0].value, 'object');
assert.ok(hostQuery.some((event) => event.locations?.some((loc) => loc.start > 0)));
const t04Controls = await skotel.update(
  'setcps(1); s("bd").bank("garden").n(0.5).note("C##-2").freq(440).speed(-2).unit("c").begin(0.25).end(0.75)',
);
assert.equal(t04Controls.ok, true);
const t04Event = skotel.query(0, 1)[0];
assert.deepEqual(
  {
    s: t04Event.value.s,
    bank: t04Event.value.bank,
    n: t04Event.value.n,
    note: t04Event.value.note,
    freq: t04Event.value.freq,
    speed: t04Event.value.speed,
    unit: t04Event.value.unit,
    begin: t04Event.value.begin,
    end: t04Event.value.end,
    onsetBegin: t04Event.begin,
    onsetEnd: t04Event.end,
    wholeBegin: t04Event.wholeBegin,
    wholeEnd: t04Event.wholeEnd,
  },
  {
    s: 'bd',
    bank: 'garden',
    n: 0.5,
    note: 'C##-2',
    freq: 440,
    speed: -2,
    unit: 'c',
    begin: 0.25,
    end: 0.75,
    onsetBegin: 0,
    onsetEnd: 1,
    wholeBegin: 0,
    wholeEnd: 1,
  },
  'T04 sampler controls must pass through independently from event timing',
);

const tonal = await skotel.update('n("0 2 4").scale("C:major").note()');
assert.equal(tonal.ok, true);
assert.equal(tonal.cps, 1);
const tonalQuery = skotel.query(0, 1);
assert.equal(
  JSON.stringify(tonalQuery.map((event) => event.value.note?.note ?? event.value.note)),
  JSON.stringify(['C3', 'E3', 'G3']),
  'tonal scale should produce note events',
);

const beforeFailure = skotel.query(0, 1);
const failure = await skotel.update('note("c4"');
assert.equal(failure.ok, false);
assert.equal(failure.cps, 1);
assert.equal(JSON.stringify(skotel.query(0, 1)), JSON.stringify(beforeFailure), 'failed update must preserve the active pattern');

const cpm = await skotel.update('setcpm(120); note("c4")');
assert.equal(cpm.ok, true);
assert.equal(cpm.cps, 2);
assert.equal(skotel.query(0, 1)[0].value.note, 'c4');

const corpusResults = new Map();
for (const [index, testCase] of referenceCases.entries()) {
  corpusResults.set(testCase.id, await compareReferenceCase(testCase, index + 1));
}

const stateCorpus = corpusResults.get('REF-03-state');
const perturbedStateEvents = jsonClone(stateCorpus.actualQueries);
perturbedStateEvents[0][0].value.timeCycles += 1;
assert.throws(
  () => compareCorpus('REF-03-state perturbed events', perturbedStateEvents, stateCorpus.expectedQueries),
  /REF-03-state perturbed events/,
  'event comparator must reject a changed event',
);

const t05ReferenceIds = [
  'REF-11-garden-sampler-controls',
  'REF-12-garden-chop',
  'REF-13-garden-striate',
  'REF-14-garden-slice',
  'REF-15-garden-splice',
  'REF-16-garden-loopat',
  'REF-17-garden-slice-array',
  'REF-18-garden-fit',
  'REF-19-garden-loopatcps',
  'REF-20-garden-sampler-aliases',
];
const t05ManifestCases = compatibilityManifest.cases.filter(({ id }) => t05ReferenceIds.includes(id));
assert.deepEqual(t05ManifestCases.map(({ id }) => id), t05ReferenceIds, 'T05 reference case set changed');
for (const [index, testCase] of t05ManifestCases.entries()) {
  const scheduler = testCase.scheduler;
  context.__skotelSetState({
    cycle: scheduler.timeCycles,
    cps: scheduler.cps,
    started: scheduler.started,
    generation: 100 + index,
  });
  compareCorpus(
    `${testCase.id} update`,
    jsonClone(await skotel.update(testCase.source)),
    { ok: true, cps: scheduler.cps },
  );
  for (const [queryIndex, query] of testCase.queries.entries()) {
    const events = jsonClone(skotel.query(query.begin, query.end));
    assert.equal(events.length, query.expectedEvents.length, `${testCase.id} query ${queryIndex} event count`);
    for (const [eventIndex, expected] of query.expectedEvents.entries()) {
      const actual = events[eventIndex];
      if (Object.hasOwn(expected, 'begin')) {
        assert.equal(actual.begin, expected.begin, `${testCase.id} event ${eventIndex} begin`);
      }
      if (Object.hasOwn(expected, 'end')) {
        assert.equal(actual.end, expected.end, `${testCase.id} event ${eventIndex} end`);
      }
      for (const [key, value] of Object.entries(expected.value)) {
        compareCorpus(`${testCase.id} event ${eventIndex} value.${key}`, actual.value[key], value);
      }
    }
  }
}

context.__skotelSetState({ cycle: 0, cps: 0.5, started: false, generation: 5000 });
const sampleSourceUpdate = await skotel.update(`
  samples('${sampleGithubReference}');
  aliasBank('${sampleAliasMapReference}');
  soundAlias('kit_bd', 'kick-copy');
  globalThis.firstDuration = await getDuration('kick-copy', -1);
  globalThis.secondDuration = await getDur('kick-copy', -1);
  note('c3').s('kick-copy').n(1.5)
`);
assert.deepEqual(jsonClone(sampleSourceUpdate), { ok: true, cps: 0.5 }, 'local github sample map and alias source must register offline');
const sampleSourceEvent = skotel.query(0, 1)[0];
assert.equal(sampleSourceEvent.value.s, 'kick-copy', 'sound aliases preserve the source event name');
assert.deepEqual(
  JSON.parse(JSON.stringify(sampleSourceEvent.__skotelSample)),
  {
    alias: 'kick-copy',
    nativeAlias: 'garden_bd',
    sourceReference: sampleGithubReference,
    mapName: 'garden_bd',
    baseReference: sampleBase,
    relativePath: sampleCatalogPaths[2],
    variant: 2,
    pitchKey: '',
  },
  'sample identity, alias, variant order, and exact local source mapping must be retained',
);
assert.equal(context.firstDuration, 0.5, 'getDuration uses rounded negative modulo selection');
assert.equal(context.secondDuration, 0.5, 'getDur aliases getDuration');
assert.deepEqual(samplePreparations, [
  ['garden_bd', 2, ''],
  ['garden_bd', 2, ''],
], 'duration helpers prepare only the selected local variant');

const sampleOptionsUpdate = await skotel.update(`
  await samples('${sampleGithubReference}', '', { prebake: true, tag: 'drum-machines' });
  note('c3').s('garden_bd')
`);
assert.deepEqual(
  jsonClone(sampleOptionsUpdate),
  { ok: true, cps: 0.5 },
  'samples accepts the pinned registration options argument',
);
const sampleOptionsMetadata = skotel.query(0, 1)[0].__skotelSample;
assert.equal(sampleOptionsMetadata.prebake, true, 'prebake remains in the candidate registration domain');
assert.equal(sampleOptionsMetadata.tag, 'drum-machines', 'tag remains in the candidate registration domain');

const objectMapUpdate = await skotel.update(`
  samples({
    _base: '${sampleBase}',
    garden_pitch: {
      _base: 'https://raw.githubusercontent.com/mot4i/garden/${sampleSourceVersion}/',
      C3: ['garden_bd/kick01.wav', 'garden_bd/kick02.wav', 'garden_bd/kick03.wav'],
      E3: ['garden_bd/kick04.wav'],
    },
    garden_bd: ['garden_bd/kick01.wav', 'garden_bd/kick02.wav', 'garden_bd/kick03.wav'],
  });
  note('e3').s('garden_pitch').n(0)
`);
assert.deepEqual(jsonClone(objectMapUpdate), { ok: true, cps: 0.5 }, 'object, pitch-map, URL-base, and ordered _base registrations must work offline');
const objectMapEvent = skotel.query(0, 1)[0];
assert.deepEqual(
  JSON.parse(JSON.stringify(objectMapEvent.__skotelSample)),
  {
    alias: 'garden_pitch',
    nativeAlias: 'garden_bd',
    sourceReference: '',
    mapName: 'garden_pitch',
    baseReference: sampleBase,
    relativePath: 'garden_bd/kick04.wav',
    variant: 0,
    pitchKey: 'E3',
  },
  'pitch map metadata uses the selected pitch key and the map entry base in iteration order',
);

const reservedBaseMapUpdate = await skotel.update(`
  samples({
    _base: '${sampleBase}',
    ordinary_bank: {
      _base: '${sampleBase}',
      C3: ['garden_bd/kick01.wav', 'garden_bd/kick02.wav'],
      E3: 'garden_bd/kick03.wav',
    },
  });
  note('c3').s('ordinary_bank').n(1)
`);
assert.deepEqual(jsonClone(reservedBaseMapUpdate), { ok: true, cps: 0.5 }, 'object maps allow per-entry _base with string and array variants');
const reservedBaseMapEvent = skotel.query(0, 1)[0];
assert.deepEqual(
  JSON.parse(JSON.stringify(reservedBaseMapEvent.__skotelSample)),
  {
    alias: 'ordinary_bank',
    nativeAlias: 'garden_bd',
    sourceReference: '',
    mapName: 'ordinary_bank',
    baseReference: sampleBase,
    relativePath: sampleCatalogPaths[1],
    variant: 1,
    pitchKey: 'C3',
  },
  'per-entry _base is metadata, while ordinary pitch variants preserve their exact local mapping',
);
const reservedBaseStringVariantUpdate = await skotel.update(`
  samples({
    _base: '${sampleBase}',
    ordinary_bank: {
      _base: '${sampleBase}',
      E3: 'garden_bd/kick03.wav',
    },
  });
  note('e3').s('ordinary_bank').n(0)
`);
assert.deepEqual(
  jsonClone(reservedBaseStringVariantUpdate),
  { ok: true, cps: 0.5 },
  'object map string variants remain selectable when both map levels carry _base metadata',
);
assert.deepEqual(
  JSON.parse(JSON.stringify(skotel.query(0, 1)[0].__skotelSample)),
  {
    alias: 'ordinary_bank',
    nativeAlias: 'garden_bd',
    sourceReference: '',
    mapName: 'ordinary_bank',
    baseReference: sampleBase,
    relativePath: sampleCatalogPaths[2],
    variant: 2,
    pitchKey: 'E3',
  },
  'string-valued pitch variants survive per-entry _base metadata',
);

const mapLevelBase = 'https://catalog.example.invalid/map-level/';
const entryBase = 'https://catalog.example.invalid/per-entry/';
const statefulEntryBaseUpdate = await skotel.update(`
  samples({
    _base: '${mapLevelBase}',
    map_level_bank: ['map-level.wav'],
    override_bank: { _base: '${entryBase}', C3: 'override.wav' },
    following_bank: ['following.wav'],
  });
  stack(s('map_level_bank'), s('following_bank'))
`);
assert.deepEqual(
  jsonClone(statefulEntryBaseUpdate),
  { ok: true, cps: 0.5 },
  'sample-map registration accepts a map base followed by a per-entry base',
);
const statefulEntryBaseEvents = skotel.query(0, 1)
  .filter((event) => event.__skotelSample)
  .map((event) => ({ alias: event.__skotelSample.alias, base: event.__skotelSample.baseReference }));
assert.deepEqual(
  jsonClone(statefulEntryBaseEvents),
  [
    { alias: 'map_level_bank', base: mapLevelBase },
    { alias: 'following_bank', base: entryBase },
  ],
  'pinned samples(map) carries an entry _base forward while later entries omit it',
);

const topLevelBaseUpdate = await skotel.update(`
  samples({ _base: '${sampleBase}' });
  note('c3').s('_base')
`);
assert.deepEqual(jsonClone(topLevelBaseUpdate), { ok: true, cps: 0.5 }, 'a map may contain only its top-level base metadata');
assert.equal(
  Object.hasOwn(skotel.query(0, 1)[0], '__skotelSample'),
  false,
  'top-level _base metadata is never registered as a sound',
);

const futureWindowPattern = await skotel.update('setcps(4); s("~ bd").slow(6)');
assert.deepEqual(jsonClone(futureWindowPattern), { ok: true, cps: 4 }, 'future-window sample pattern is accepted at four CPS');
assert.deepEqual(
  jsonClone(skotel.query(0, 2).map((event) => event.value.s)),
  [],
  'the initial validation window [0, 2) contains no sample onset',
);
assert.deepEqual(
  jsonClone(skotel.query(2, 4).map((event) => ({ begin: event.begin, end: event.end, s: event.value.s }))),
  [{ begin: 3, end: 4, s: 'bd' }],
  'the first ordinary pinned-pattern event begins at cycle 3 in [2, 4)',
);
assert.deepEqual(
  jsonClone(skotel.query(8, 10).map((event) => ({ begin: event.begin, end: event.end, s: event.value.s }))),
  [{ begin: 9, end: 10, s: 'bd' }],
  'the next ordinary pinned-pattern event begins at cycle 9 in [8, 10)',
);

const activeSampleEvents = JSON.stringify(skotel.query(0, 1));
const blockedNetworkUpdate = await skotel.update("samples('https://example.invalid/missing.json'); note('c4')");
assert.equal(blockedNetworkUpdate.ok, false, 'unknown sample-map URLs must reject without network fallback');
assert.match(blockedNetworkUpdate.error, /local catalog|network disabled/i);
assert.equal(JSON.stringify(skotel.query(0, 1)), activeSampleEvents, 'a rejected sample-map update preserves the prior candidate registry and pattern');
console.log(JSON.stringify({
  ok: true,
  cps: cpm.cps,
  hostEvents: hostQuery.length,
  sourceLocations: hostQuery.filter((event) => event.locations).length,
  tonalNotes: tonalQuery.map((event) => event.value.note?.note ?? event.value.note),
  failedUpdatePreserved: true,
  referenceCases: referenceCases.length,
  perturbedReferenceRejected: true,
}));
