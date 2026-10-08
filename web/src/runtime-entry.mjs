import * as core from '@strudel/core';
import * as edo from '@strudel/edo';
import * as mini from '@strudel/mini';
import * as tonal from '@strudel/tonal';
import { transpiler } from '@strudel/transpiler';
import * as xen from '@strudel/xen';

const {
  Fraction,
  Hap,
  Pattern,
  State,
  TimeSpan,
  isPattern,
  setCpsFunc,
  setIsStarted,
  setPattern: setSchedulerPattern,
  setTime,
  silence,
  stack,
} = core;

const DEFAULT_CPS = 0.5;
const MAX_CPS = 64;
let activePattern;
let activeSource = '';
let activeCps = DEFAULT_CPS;
let candidateCps = DEFAULT_CPS;
let stateCycle = 0;
let stateCps = DEFAULT_CPS;
let stateStarted = false;
let stateGeneration = 0;
let candidateLabels;
let candidateEach;
let candidateAll = [];
let candidateSampleRegistry;
let activeSampleRegistry = { sounds: new Map(), aliasSources: new Map() };
const sampleCatalog = globalThis.__skotelSampleCatalog || {
  maps: {}, aliasMaps: {}, assetByUrl: {}, assetBySourceAndUrl: {},
};

function installScope() {
  Object.assign(globalThis, core, edo, mini, tonal, xen);
  globalThis.setTime = setTime;
}

installScope();

// Labels are part of Strudel's source syntax. The headless slice collects them
// and stacks the same patterns after the upstream transpiler has rewritten `x:`.
Pattern.prototype.p = function (id) {
  candidateLabels?.push({ id, pattern: this });
  return this;
};
Pattern.prototype.q ??= function () {
  return silence;
};

globalThis.setcps = (value) => {
  const cps = Number(value);
  if (!Number.isFinite(cps) || cps <= 0 || cps > MAX_CPS) {
    throw new Error(`setcps expects a positive finite number, got ${value}`);
  }
  candidateCps = cps;
  return silence;
};
globalThis.setCps = globalThis.setcps;
globalThis.setcpm = (value) => {
  const cpm = Number(value);
  if (!Number.isFinite(cpm) || cpm <= 0 || cpm / 60 > MAX_CPS) {
    throw new Error(`setcpm expects a positive finite number, got ${value}`);
  }
  candidateCps = cpm / 60;
  return silence;
};
globalThis.setCpm = globalThis.setcpm;
globalThis.hush = () => silence;
globalThis.each = (transform) => {
  candidateEach = transform;
  return silence;
};
globalThis.all = (transform) => {
  candidateAll.push(transform);
  return silence;
};

function sampleName(value) {
  return String(value).toLowerCase().replace(/\s+/g, '_');
}

function copySampleRegistry(registry) {
  return {
    sounds: new Map(registry.sounds),
    aliasSources: new Map(registry.aliasSources),
  };
}

function githubSamplePath(base, subpath = '') {
  if (!base.startsWith('github:')) throw new Error('expected "github:" sample identity');
  let path = base.slice('github:'.length);
  if (path.endsWith('/')) path = path.slice(0, -1);
  const components = path.split('/');
  const user = components[0];
  const repo = components.length >= 2 ? components[1] : 'samples';
  const branch = components.length >= 3 ? components[2] : 'main';
  const remainder = components.slice(3);
  remainder.push(subpath || '');
  return `https://raw.githubusercontent.com/${user}/${repo}/${branch}/${remainder.join('/')}`;
}

function localSampleMap(reference) {
  let normalizedReference = reference;
  if (reference.startsWith('github:') && !reference.endsWith('.json')) {
    normalizedReference = `${reference.replace(/\/$/, '')}/strudel.json`;
  }
  const catalogMaps = sampleCatalog.maps || {};
  const resolvedReference = [normalizedReference, reference].find((candidate) =>
    Object.prototype.hasOwnProperty.call(catalogMaps, candidate));
  const sampleMap = resolvedReference === undefined ? undefined : catalogMaps[resolvedReference];
  if (!sampleMap || typeof sampleMap !== 'object') {
    throw new Error(`sample map "${reference}" is not present in the local catalog; network access is disabled`);
  }
  return { sampleMap, resolvedReference };
}

function resolveSampleBase(base) {
  let result = base;
  if (result.startsWith('bubo:')) {
    const repo = result.split(':')[1];
    result = `github:Bubobubobubobubo/dough-${repo}`;
  }
  return result.startsWith('github:') ? githubSamplePath(result) : result;
}

function sampleVariants(value, mapName, sourceReference, originalBase, effectiveBase) {
  const entries = [];
  const append = (pitchKey, variants) => {
    const paths = typeof variants === 'string' ? [variants] : variants;
    if (!Array.isArray(paths)) throw new Error(`wrong sample map format for ${mapName}`);
    paths.forEach((relativePath, variant) => {
      if (typeof relativePath !== 'string') throw new Error(`sample path for ${mapName} must be a string`);
      const fullReference = effectiveBase + relativePath;
      const scopedAssets = sampleCatalog.assetBySourceAndUrl?.[sourceReference]?.[fullReference]?.[mapName];
      const asset = Array.isArray(scopedAssets)
        ? scopedAssets.find((candidate) => candidate.variant === variant && candidate.pitchKey === (pitchKey || '')) || {}
        : sampleCatalog.assetByUrl?.[fullReference] || {};
      entries.push({
        sourceReference,
        mapName,
        originalBase,
        effectiveBase,
        relativePath,
        fullReference,
        nativeAlias: asset.nativeAlias || '',
        variant: Number.isSafeInteger(asset.variant) ? asset.variant : variant,
        pitchKey: pitchKey || asset.pitchKey || '',
        durationSeconds: Number.isFinite(asset.durationSeconds) ? asset.durationSeconds : undefined,
      });
    });
  };

  if (Array.isArray(value)) {
    append('', value);
  } else {
    for (const [pitchKey, variants] of Object.entries(value)) {
      if (pitchKey === '_base' || pitchKey === '_effectiveBase') continue;
      if (pitchKey === '__variants') {
        append('', variants);
        continue;
      }
      append(pitchKey, variants);
    }
  }
  return entries;
}

function registerSampleMap(sampleMap, sourceReference = '', baseReference = '', options = {}) {
  if (typeof sampleMap !== 'object' || sampleMap === null) {
    throw new Error('wrong sample map format');
  }
  const hasExplicitBase = baseReference !== '';
  let baseUrl = baseReference || sampleMap._base || '';
  let effectiveBaseUrl = hasExplicitBase
    ? resolveSampleBase(baseUrl)
    : sampleMap._effectiveBase || resolveSampleBase(baseUrl);
  const sampleDefinitions = new Map();
  for (const [key, rawValue] of Object.entries(sampleMap)) {
    if (key === '_base' || key === '_effectiveBase') continue;
    let value = rawValue;
    if (typeof value === 'string') value = [value];
    if (typeof value !== 'object') throw new Error(`wrong sample map format for ${key}`);
    const originalBase = value._base || baseUrl;
    if (value._base) {
      baseUrl = value._base;
      effectiveBaseUrl = value._effectiveBase || resolveSampleBase(baseUrl);
    }
    const effectiveBase = value._effectiveBase || effectiveBaseUrl;
    const entries = sampleVariants(value, key, sourceReference, originalBase, effectiveBase);
    const definition = {
      key,
      mapName: key,
      sourceReference,
      baseReference: originalBase,
      effectiveBase,
      prebake: options?.prebake,
      tag: options?.tag,
      entries,
    };
    candidateSampleRegistry.sounds.set(sampleName(key), definition);
    sampleDefinitions.set(key, definition);
  }
  return sampleDefinitions;
}

function samples(sampleMap, baseUrl = '', options = {}) {
  if (typeof sampleMap === 'string') {
    const { sampleMap: localMap, resolvedReference } = localSampleMap(sampleMap);
    registerSampleMap(localMap, resolvedReference, baseUrl, options);
    return Promise.resolve();
  }
  registerSampleMap(sampleMap, '', baseUrl, options);
  return Promise.resolve();
}

function aliasBankMap(aliasMap, sourceReference = '') {
  if (!aliasMap || typeof aliasMap !== 'object' || Array.isArray(aliasMap)) {
    throw new Error('sample alias map must be an object');
  }
  const normalized = {};
  for (const [key, value] of Object.entries(aliasMap)) {
    normalized[key.toLowerCase()] = value;
  }
  for (const [name, definition] of [...candidateSampleRegistry.sounds]) {
    const [bank, suffix] = name.split('_');
    if (!suffix) continue;
    const aliases = normalized[bank];
    if (typeof aliases === 'string') {
      candidateSampleRegistry.sounds.set(sampleName(`${aliases}_${suffix}`), definition);
    } else if (Array.isArray(aliases)) {
      for (const alias of aliases) {
        candidateSampleRegistry.sounds.set(sampleName(`${alias}_${suffix}`), definition);
      }
    }
  }
  if (sourceReference) candidateSampleRegistry.aliasSources.set(sourceReference, normalized);
}

function aliasBank(...args) {
  if (args.length === 1) {
    if (typeof args[0] === 'string') {
      const aliasMap = sampleCatalog.aliasMaps?.[args[0]];
      if (!aliasMap) {
        throw new Error(`sample alias map "${args[0]}" is not present in the local catalog; network access is disabled`);
      }
      aliasBankMap(aliasMap, args[0]);
    } else {
      aliasBankMap(args[0]);
    }
  } else if (args.length === 2) {
    aliasBankMap({ [args[0]]: args[1] });
  } else {
    throw new Error(`aliasMap expects 1 or 2 arguments, received ${args.length}`);
  }
  return Promise.resolve();
}

function soundAlias(original, alias) {
  const definition = candidateSampleRegistry.sounds.get(sampleName(original));
  if (definition == null) {
    console.warn('soundAlias: original sound not found');
    return;
  }
  candidateSampleRegistry.sounds.set(sampleName(alias), definition);
}

function parseSampleMidi(note) {
  const match = /^([a-g])([#bsf]*)(-?\d*)$/i.exec(note);
  if (!match) return undefined;
  const chroma = { c: 0, d: 2, e: 4, f: 5, g: 7, a: 9, b: 11 }[match[1].toLowerCase()];
  const offset = [...match[2]].reduce((sum, item) => sum + ({ '#': 1, s: 1, b: -1, f: -1 }[item]), 0);
  const octave = match[3] === '' ? 3 : Number(match[3]);
  return (octave + 1) * 12 + chroma + offset;
}

function selectedSample(definition, selection, targetMidi = 36) {
  const pitchKeys = [...new Set(definition.entries.map(({ pitchKey }) => pitchKey))];
  let pitchKey = '';
  if (pitchKeys.some(Boolean)) {
    let closestDistance = Infinity;
    for (const key of pitchKeys) {
      if (!key || key.startsWith('_')) continue;
      const midi = parseSampleMidi(key);
      if (midi === undefined) throw new Error(`sample pitch-map key "${key}" is not a note`);
      const distance = Math.abs(midi - targetMidi);
      if (distance < closestDistance) {
        pitchKey = key;
        closestDistance = distance;
      }
    }
    if (!pitchKey) throw new Error(`sample pitch map "${definition.key}" has no playable pitch keys`);
  }
  const variants = definition.entries.filter((entry) => entry.pitchKey === pitchKey);
  if (variants.length === 0) throw new Error(`sample "${definition.key}" has no variants`);
  const numericSelection = Number(selection);
  const rounded = Math.round(Number.isFinite(numericSelection) ? numericSelection : 0);
  const index = ((rounded % variants.length) + variants.length) % variants.length;
  return variants[index];
}

function sampleForEvent(value) {
  const name = typeof value.s === 'string' ? value.s : value.sound;
  if (typeof name !== 'string') return undefined;
  const lookup = value.bank ? sampleName(`${value.bank}_${name}`) : sampleName(name);
  const definition = (candidateSampleRegistry || activeSampleRegistry).sounds.get(lookup);
  if (!definition) return undefined;
  const targetMidi = typeof value.freq === 'number'
    ? 69 + 12 * Math.log2(value.freq / 440)
    : typeof value.note === 'string' ? parseSampleMidi(value.note) ?? 36
      : typeof value.note === 'number' ? value.note : 36;
  const entry = selectedSample(definition, value.n ?? 0, targetMidi);
  const identity = {
    alias: name,
    nativeAlias: entry.nativeAlias,
    sourceReference: entry.sourceReference,
    mapName: entry.mapName,
    baseReference: entry.originalBase,
    relativePath: entry.relativePath,
    variant: entry.variant,
    pitchKey: entry.pitchKey,
  };
  if (definition.prebake !== undefined) identity.prebake = definition.prebake;
  if (definition.tag !== undefined) identity.tag = definition.tag;
  return identity;
}

async function getDuration(sound, n = 0) {
  const definition = candidateSampleRegistry?.sounds.get(sampleName(sound));
  if (!definition) throw new Error(`sample "${sound}" is not registered in this Update`);
  const entry = selectedSample(definition, n);
  const prepare = globalThis.__skotelPrepareSample;
  if (typeof prepare === 'function' && entry.nativeAlias) {
    const result = await prepare(entry.nativeAlias, entry.variant, entry.pitchKey);
    const duration = typeof result === 'number' ? result : result?.durationSeconds;
    if (Number.isFinite(duration) && duration >= 0) return duration;
  }
  if (Number.isFinite(entry.durationSeconds) && entry.durationSeconds >= 0) return entry.durationSeconds;
  throw new Error(`sample duration for "${sound}" is unavailable in the local catalog`);
}

globalThis.samples = samples;
globalThis.aliasBank = aliasBank;
globalThis.soundAlias = soundAlias;
globalThis.getDuration = getDuration;
globalThis.getDur = getDuration;

function setState(snapshot) {
  if (snapshot === null || typeof snapshot !== 'object') {
    throw new Error('scheduler state must be an object');
  }
  const cycle = Number(snapshot.cycle);
  const cps = Number(snapshot.cps);
  const generation = Number(snapshot.generation);
  if (!Number.isFinite(cycle) || cycle < 0) {
    throw new Error('scheduler cycle must be a finite non-negative number');
  }
  if (!Number.isFinite(cps) || cps <= 0 || cps > MAX_CPS) {
    throw new Error(`scheduler cps must be in (0, ${MAX_CPS}] cycles per second`);
  }
  if (typeof snapshot.started !== 'boolean') {
    throw new Error('scheduler started state must be boolean');
  }
  if (!Number.isSafeInteger(generation) || generation < 0) {
    throw new Error('scheduler generation must be a non-negative safe integer');
  }
  stateCycle = cycle;
  stateCps = cps;
  stateStarted = snapshot.started;
  stateGeneration = generation;
  candidateCps = stateCps;
  setTime(() => stateCycle);
  setCpsFunc(() => candidateCps);
  setIsStarted(stateStarted);
}

// Skotel keeps the frozen nonzero cycle visible while paused; pinned Cyclist.now()
// returns zero when stopped, so this adaptation is deliberate at the boundary.
setTime(() => stateCycle);
setCpsFunc(() => candidateCps);
setState({ cycle: 0, cps: DEFAULT_CPS, started: false, generation: 0 });

function errorText(error) {
  return error instanceof Error ? error.message : String(error);
}

async function evaluateSource(source) {
  if (typeof source !== 'string' || source.trim() === '') {
    throw new Error('source must be a non-empty string');
  }

  candidateCps = stateCps;
  candidateLabels = [];
  candidateEach = undefined;
  candidateAll = [];

  const meta = transpiler(source, {
    addReturn: true,
    wrapAsync: true,
  });

  const value = await Function(`"use strict"; return ${meta.output}`)();
  const labelled = candidateLabels.map(({ pattern }) => pattern).filter(isPattern);
  let pattern = labelled.length ? stack(...labelled) : value;

  if (candidateEach && labelled.length) {
    pattern = stack(...labelled.map((item) => candidateEach(item)));
  }
  for (const transform of candidateAll) {
    pattern = typeof transform === 'function' ? transform(pattern) : pattern;
  }

  if (!isPattern(pattern)) {
    throw new Error('source did not evaluate to a Strudel pattern');
  }
  return { pattern, meta };
}

function cloneJson(value, seen = []) {
  if (value === null || typeof value === 'string' || typeof value === 'boolean') {
    return value;
  }
  if (typeof value === 'number') {
    if (!Number.isFinite(value)) throw new Error('event value contains a non-finite number');
    return value;
  }
  if (typeof value === 'undefined') return undefined;
  if (typeof value !== 'object') {
    throw new Error(`event value contains unsupported ${typeof value}`);
  }
  if (seen.includes(value)) throw new Error('event value contains a cycle');
  seen.push(value);
  let result;
  if (Array.isArray(value)) {
    result = value.map((item) => cloneJson(item, seen));
  } else {
    result = {};
    for (const key of Object.keys(value)) {
      const item = cloneJson(value[key], seen);
      if (typeof item !== 'undefined') result[key] = item;
    }
  }
  seen.pop();
  return result;
}

function publicValue(value) {
  const copy = cloneJson(value);
  if (typeof copy === 'undefined') throw new Error('event value must be JSON-safe');
  return copy !== null && typeof copy === 'object' ? copy : { value: copy };
}

function numberTime(time) {
  const value = Number(time);
  if (!Number.isFinite(value)) throw new Error(`invalid musical time ${time}`);
  return value;
}

function publicEvent(hap) {
  const whole = hap.whole || hap.part;
  const event = {
    begin: numberTime(hap.part.begin),
    end: numberTime(hap.part.end),
    wholeBegin: numberTime(whole.begin),
    wholeEnd: numberTime(whole.end),
    value: publicValue(hap.value),
  };
  const locations = hap.context?.locations;
  if (locations?.length) event.locations = cloneJson(locations);
  const sample = sampleForEvent(event.value);
  if (sample) {
    Object.defineProperty(event, '__skotelSample', {
      configurable: false,
      enumerable: false,
      writable: false,
      value: sample,
    });
  }
  return event;
}

function validatePattern(pattern, cps) {
  const state = new State(new TimeSpan(Fraction(0), Fraction(1)), {
    _cps: cps,
    cyclist: 'cyclist',
  });
  const haps = pattern.query(state);
  for (const hap of haps) {
    if (hap.hasOnset()) publicEvent(hap);
  }
}

async function update(source) {
  const previousCps = activeCps;
  candidateSampleRegistry = copySampleRegistry(activeSampleRegistry);
  try {
    const { pattern } = await evaluateSource(source);
    validatePattern(pattern, candidateCps);
    activePattern = pattern;
    activeSource = source;
    activeCps = candidateCps;
    stateCps = activeCps;
    activeSampleRegistry = candidateSampleRegistry;
    setSchedulerPattern(activePattern);
    return { ok: true, cps: activeCps };
  } catch (error) {
    candidateLabels = undefined;
    return { ok: false, error: errorText(error), cps: previousCps };
  } finally {
    candidateCps = activeCps;
    candidateLabels = undefined;
    candidateEach = undefined;
    candidateAll = [];
    candidateSampleRegistry = undefined;
  }
}

function query(begin, end) {
  const from = numberTime(begin);
  const to = numberTime(end);
  if (to < from) throw new Error('query end must be greater than or equal to begin');
  if (!activePattern) return [];

  // Match Cyclist's controls and onset filtering exactly; these are musical
  // cycles, never seconds, and no scheduler/timer is consulted.
  return activePattern
    .queryArc(from, to, { _cps: candidateCps, cyclist: 'cyclist' })
    .filter((hap) => hap.hasOnset())
    .map(publicEvent);
}

Object.defineProperty(globalThis, '__skotelSetState', {
  configurable: false,
  enumerable: false,
  writable: false,
  value: setState,
});
globalThis.skotel = { update, query };

// Keep these references alive in minified builds and make the sync boundary
// obvious to host diagnostics without adding another evaluation API.
void activeSource;
void stateGeneration;
void Hap;
