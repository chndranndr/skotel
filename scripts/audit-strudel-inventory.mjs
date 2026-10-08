#!/usr/bin/env node
/*
 * Usage: node scripts/audit-strudel-inventory.mjs [--output-dir build/m1]
 *
 * Reads pinned Strudel sources and writes:
 *   <output-dir>/strudel-source-audit.json
 *   <output-dir>/strudel-package-exports.json
 *
 * The command is a static, read-only source audit. It never executes vendor
 * code and never updates the existing reports or the compatibility matrix.
 */

import { createHash } from 'node:crypto';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { existsSync, statSync } from 'node:fs';
import { dirname, extname, relative, resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parse } from '../web/node_modules/acorn/dist/acorn.mjs';

const repoRoot = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const vendorRoot = resolve(repoRoot, 'vendor', 'strudel');
const defaultOutputDir = resolve(repoRoot, 'build', 'm1');
const sourcePin = 'vendor/strudel @ c57320a2dea420c319ef66ce9af3e2b7c46479ba';
const coreRoot = resolve(vendorRoot, 'packages', 'core');
const controlsPath = resolve(coreRoot, 'controls.mjs');
const patternFiles = [
  'controls.mjs',
  'euclid.mjs',
  'impure.mjs',
  'pattern.mjs',
  'pick.mjs',
  'repl.mjs',
  'signal.mjs',
  'speak.mjs',
].map((file) => resolve(coreRoot, file));
const exportPackages = ['core', 'edo', 'mini', 'tonal', 'transpiler', 'xen'];
const expectedEvidence = {
  pattern: {
    rawRegisterCallSites: 132,
    literalRegisterSites: 130,
    stepRegisterSites: 6,
    dynamicHelperSites: 2,
  },
  controls: {
    registerControlCallExpressions: 269,
    directLiteralSites: 267,
    registerMultiControlGroups: 8,
    matrixExpansionCount: 81,
  },
  exports: { core: 897, edo: 2, mini: 13, tonal: 19, transpiler: 8, xen: 7 },
};

const moduleCache = new Map();
const sourceHashes = new Map();

function usage() {
  console.log('Usage: node scripts/audit-strudel-inventory.mjs [--output-dir build/m1]');
  console.log('Writes deterministic source-audit JSON and package-export JSON under the output directory.');
}

function outputDirFromArgs(args) {
  if (args.includes('--help') || args.includes('-h')) {
    usage();
    process.exit(0);
  }
  const index = args.indexOf('--output-dir');
  if (index === -1) return defaultOutputDir;
  const value = args[index + 1];
  if (!value || value.startsWith('-')) throw new Error('--output-dir requires a directory');
  return resolve(repoRoot, value);
}

function repoPath(file) {
  return relative(repoRoot, file).split(sep).join('/');
}

function hash(bytes) {
  return createHash('sha256').update(bytes).digest('hex');
}

async function loadModule(file) {
  const absolute = resolve(file);
  if (moduleCache.has(absolute)) return moduleCache.get(absolute);
  const bytes = await readFile(absolute);
  const text = bytes.toString('utf8');
  const comments = [];
  const ast = parse(text, {
    ecmaVersion: 'latest',
    sourceType: 'module',
    locations: true,
    onComment: comments,
  });
  const loaded = { file: absolute, text, ast, comments };
  moduleCache.set(absolute, loaded);
  sourceHashes.set(repoPath(absolute), hash(bytes));
  return loaded;
}

function isStatementBoundary(node) {
  return [
    'BlockStatement',
    'ExportDefaultDeclaration',
    'ExportNamedDeclaration',
    'ExpressionStatement',
    'ForStatement',
    'ReturnStatement',
    'ThrowStatement',
    'VariableDeclaration',
  ].includes(node.type);
}

function walk(node, visit, ancestors = [], context = {}) {
  if (!node || typeof node !== 'object') return;
  let nextContext = context;
  if (node.type === 'ExportDefaultDeclaration' || node.type === 'ExportNamedDeclaration') {
    nextContext = { statementStart: node.start, statementKind: 'export' };
  } else if (isStatementBoundary(node) && (context.statementKind !== 'export' || node.type === 'BlockStatement')) {
    nextContext = { statementStart: node.start, statementKind: 'statement' };
  }
  if (typeof node.type === 'string') visit(node, { ancestors, ...nextContext });
  for (const [key, value] of Object.entries(node)) {
    if (key === 'loc' || key === 'start' || key === 'end') continue;
    if (Array.isArray(value)) {
      for (const child of value) walk(child, visit, [...ancestors, node], nextContext);
    } else if (value && typeof value === 'object') {
      walk(value, visit, [...ancestors, node], nextContext);
    }
  }
}

function lineOf(node) {
  return node.loc?.start.line ?? 0;
}

function stringLiteral(node) {
  return node?.type === 'Literal' && typeof node.value === 'string' ? node.value : null;
}

function literalNames(node) {
  const value = stringLiteral(node);
  if (value !== null) return [value];
  if (node?.type === 'ArrayExpression' && node.elements.every((item) => stringLiteral(item) !== null)) {
    return node.elements.map((item) => stringLiteral(item));
  }
  return null;
}

function bindingName(node, text) {
  if (!node) return '';
  if (node.type === 'Identifier') return node.name;
  if (node.type === 'AssignmentPattern') return bindingName(node.left, text);
  if (node.type === 'RestElement') return bindingName(node.argument, text);
  return text.slice(node.start, node.end);
}

function formalParams(fn, text) {
  if (!fn || !Array.isArray(fn.params)) return [];
  return fn.params.map((param) => ({
    name: bindingName(param, text),
    defaultSource: param.type === 'AssignmentPattern' ? text.slice(param.right.start, param.right.end) : null,
  }));
}

function bodyDefaults(fn, text) {
  const defaults = [];
  if (!fn?.body) return defaults;
  walk(fn.body, (node) => {
    if (node.type !== 'AssignmentPattern') return;
    defaults.push({
      name: bindingName(node.left, text),
      defaultSource: text.slice(node.right.start, node.right.end),
    });
  });
  return defaults;
}

function callbackDetails(fn, text) {
  if (!fn || !['ArrowFunctionExpression', 'FunctionExpression'].includes(fn.type)) {
    return { formalParams: null, formalApiParams: null, patternParam: null, sourceBodyDefaults: [] };
  }
  const params = formalParams(fn, text);
  const patternParam = params.at(-1)?.name ?? null;
  return {
    formalParams: params,
    formalApiParams: params.slice(0, -1).map((param) => param.name),
    patternParam,
    sourceBodyDefaults: bodyDefaults(fn, text),
  };
}

function dynamicHelperFormalParams(loaded, call, context) {
  const callback = call.arguments[1];
  if (callback?.type !== 'Identifier') return callbackDetails(callback, loaded.text).formalParams;

  const helper = [...context.ancestors]
    .reverse()
    .find((ancestor) => ancestor.type === 'FunctionDeclaration' && ['register', 'stepRegister'].includes(ancestor.id?.name));
  if (!helper || !helper.params.some((param) => bindingName(param, loaded.text) === callback.name)) return null;

  let implementation = helper;
  if (helper.id.name === 'stepRegister') {
    walk(loaded.ast, (node) => {
      if (!implementation || node.type !== 'FunctionDeclaration' || node.id?.name !== 'register') return;
      implementation = node;
    });
  }
  if (implementation.id.name !== 'register') return null;

  let argsParam;
  let patternParam;
  walk(implementation.body, (node) => {
    if (argsParam) return;
    const isDeclaration = node.type === 'VariableDeclarator' && node.id?.type === 'Identifier' && node.id.name === 'pfunc';
    const isAssignment = node.type === 'AssignmentExpression' && node.left?.type === 'Identifier' && node.left.name === 'pfunc';
    if (!isDeclaration && !isAssignment) return;
    const initializer = isDeclaration ? node.init : node.right;
    if (!['ArrowFunctionExpression', 'FunctionExpression'].includes(initializer?.type)) return;
    argsParam = initializer.params[0];
    walk(initializer.body, (child) => {
      if (patternParam || child.type !== 'VariableDeclarator' || child.id?.type !== 'Identifier' || child.id.name !== 'pat') return;
      patternParam = child.id;
    });
  });
  if (!argsParam || !patternParam) return null;

  return [
    formalParams({ params: [argsParam] }, loaded.text)[0],
    { name: bindingName(patternParam, loaded.text), defaultSource: null },
  ];
}

function jsdocParamTags(comments, text, statementStart) {
  if (statementStart === undefined) return [];
  const comment = comments
    .filter((item) => item.type === 'Block' && item.end <= statementStart && /^\s*\*/.test(item.value))
    .at(-1);
  if (!comment || text.slice(comment.end, statementStart).trim()) return [];
  return comment.value
    .split(/\r?\n/)
    .map((line) => line.replace(/^\s*\* ?/, ''))
    .filter((line) => line.trimStart().startsWith('@param'))
    .map((line) => line.trim());
}

function patternSite(loaded, call, context, names, siteSymbol) {
  const details = callbackDetails(call.arguments[1], loaded.text);
  return {
    path: repoPath(loaded.file),
    line: lineOf(call),
    siteSymbol,
    formalParams: details.formalParams,
    rawParamTags: jsdocParamTags(loaded.comments, loaded.text, context.statementStart),
    sourceBodyDefaults: details.sourceBodyDefaults,
    canonical: names[0],
    aliases: names.slice(1),
    spellings: names,
    formalApiParams: details.formalApiParams,
    patternParam: details.patternParam,
  };
}

function dynamicPatternSite(loaded, call, context) {
  return {
    path: repoPath(loaded.file),
    line: lineOf(call),
    siteSymbol: 'register',
    formalParams: dynamicHelperFormalParams(loaded, call, context),
    rawParamTags: jsdocParamTags(loaded.comments, loaded.text, context.statementStart),
    sourceBodyDefaults: [],
    rawNameExpression: loaded.text.slice(call.arguments[0].start, call.arguments[0].end),
  };
}

async function auditPattern() {
  const literalSites = [];
  const stepRegisterSites = [];
  const dynamicHelperSites = [];
  let rawRegisterCallSites = 0;
  for (const file of patternFiles) {
    const loaded = await loadModule(file);
    walk(loaded.ast, (node, context) => {
      if (node.type !== 'CallExpression' || node.callee?.type !== 'Identifier') return;
      if (node.callee.name === 'register') {
        rawRegisterCallSites += 1;
        const names = literalNames(node.arguments[0]);
        if (names) literalSites.push(patternSite(loaded, node, context, names, 'register'));
        else dynamicHelperSites.push(dynamicPatternSite(loaded, node, context));
      } else if (node.callee.name === 'stepRegister') {
        const names = literalNames(node.arguments[0]);
        if (names) stepRegisterSites.push(patternSite(loaded, node, context, names, 'stepRegister'));
      }
    });
  }

  const patternModule = await loadModule(resolve(coreRoot, 'pattern.mjs'));
  const helperDeclarations = [];
  walk(patternModule.ast, (node) => {
    if (node.type !== 'FunctionDeclaration' || !['register', 'stepRegister'].includes(node.id?.name)) return;
    helperDeclarations.push({
      path: repoPath(patternModule.file),
      line: lineOf(node),
      name: node.id.name,
      formalParams: formalParams(node, patternModule.text),
    });
  });

  const rawParamTagCount = literalSites.reduce((count, site) => count + site.rawParamTags.length, 0);
  return {
    rawRegisterCallSites,
    literalRegisterSites: literalSites.length,
    dynamicHelperSites,
    helperDeclarations,
    stepRegisterSites,
    rawParamTagCount,
    literalSitesWithParamTags: literalSites.filter((site) => site.rawParamTags.length > 0).length,
    literalSites,
  };
}

function controlParameters(ast, text, file) {
  let found;
  walk(ast, (node) => {
    if (found || node.type !== 'FunctionDeclaration' || node.id?.name !== 'createParam') return;
    walk(node.body, (child) => {
      if (found || child.type !== 'VariableDeclarator' || child.id?.type !== 'Identifier' || child.id.name !== 'func') return;
      const details = formalParams(child.init, text);
      found = {
        path: repoPath(file),
        line: lineOf(child.init),
        wrapperParams: details.map((param) => param.name),
        publicParams: details.slice(0, -1).map((param) => param.name),
      };
    });
  });
  if (!found) throw new Error('Could not derive createParam formal parameters');
  return found;
}

function controlSite(loaded, call, context, names, parameters) {
  const aliases = call.arguments.slice(1).map(stringLiteral).filter((value) => value !== null);
  const compoundKeys = names.slice(1);
  const canonical = names[0];
  return {
    path: repoPath(loaded.file),
    line: lineOf(call),
    siteSymbol: 'registerControl',
    canonical,
    aliases,
    spellings: [canonical, ...aliases],
    compoundKeys,
    formalParams: parameters.wrapperParams,
    publicParams: parameters.publicParams,
    rawParamTags: jsdocParamTags(loaded.comments, loaded.text, context.statementStart),
  };
}

function loopRange(node) {
  const init = node.init;
  const declaration = init?.type === 'VariableDeclaration' && init.declarations.length === 1 ? init.declarations[0] : null;
  const variable = declaration?.id?.type === 'Identifier' ? declaration.id.name : null;
  const min = declaration?.init?.type === 'Literal' && typeof declaration.init.value === 'number' ? declaration.init.value : null;
  const test = node.test;
  const maxValue = test?.right?.type === 'Literal' && typeof test.right.value === 'number' ? test.right.value : null;
  if (!variable || min === null || maxValue === null || test.left?.type !== 'Identifier' || test.left.name !== variable) return null;
  if (!['<', '<='].includes(test.operator)) return null;
  const increment = node.update?.type === 'UpdateExpression' && node.update.operator === '++' && node.update.argument?.name === variable;
  if (!increment) return null;
  return { variable, min, max: test.operator === '<' ? maxValue - 1 : maxValue };
}

function templateValue(node, values) {
  if (node.type !== 'TemplateLiteral') return null;
  return node.quasis
    .map((quasi, index) => `${quasi.value.cooked ?? quasi.value.raw}${index < node.expressions.length ? values[node.expressions[index].name] ?? '' : ''}`)
    .join('');
}

function matrixForCall(loaded, call, context, parameters) {
  if (call.arguments.length < 2 || call.arguments.some((argument) => argument.type !== 'TemplateLiteral')) return null;
  const loops = context.ancestors.filter((ancestor) => ancestor.type === 'ForStatement').map(loopRange).filter(Boolean);
  if (loops.length < 2) return null;
  const [outer, inner] = loops.slice(-2);
  const expansions = [];
  for (let i = outer.min; i <= outer.max; i += 1) {
    for (let j = inner.min; j <= inner.max; j += 1) {
      const values = { [outer.variable]: i, [inner.variable]: j };
      const names = call.arguments.map((argument) => templateValue(argument, values));
      expansions.push({
        path: repoPath(loaded.file),
        line: lineOf(call),
        i,
        j,
        siteSymbol: 'registerControl',
        canonical: names[0],
        aliases: names.slice(1),
        spellings: names,
        compoundKeys: [],
        formalParams: parameters.wrapperParams,
        publicParams: parameters.publicParams,
        rawParamTags: jsdocParamTags(loaded.comments, loaded.text, context.statementStart),
      });
    }
  }
  return {
    path: repoPath(loaded.file),
    line: lineOf(call),
    loopRanges: [outer, inner],
    templateArguments: call.arguments.map((argument) => loaded.text.slice(argument.start, argument.end)),
    expansionCount: expansions.length,
    expansions,
  };
}

function multiExpansions(group, parameters) {
  const names = group.names;
  const expansions = [];
  for (let index = 1; index <= group.maxControls; index += 1) {
    let theseNames;
    let theseAliases;
    if (index === 1) {
      const aliases1 = group.aliases.map((alias) => `${alias}1`);
      const names1 = names.map((name) => `${name}1`);
      theseNames = [...names];
      theseAliases = [...group.aliases, ...aliases1, ...names1];
    } else {
      theseNames = names.map((name) => `${name}${index}`);
      theseAliases = group.aliases.map((alias) => `${alias}${index}`);
    }
    const canonical = theseNames[0];
    expansions.push({
      index,
      canonical,
      aliases: theseAliases,
      spellings: [canonical, ...theseAliases],
      compoundKeys: theseNames.slice(1),
    });
  }
  return expansions;
}

async function auditControls() {
  const loaded = await loadModule(controlsPath);
  const parameters = controlParameters(loaded.ast, loaded.text, loaded.file);
  const directSites = [];
  const dynamicRegisterControlSites = [];
  const multiGroups = [];
  const matrixCandidates = [];
  let registerControlCallExpressions = 0;

  walk(loaded.ast, (node, context) => {
    if (node.type !== 'CallExpression' || node.callee?.type !== 'Identifier') return;
    if (node.callee.name === 'registerControl') {
      registerControlCallExpressions += 1;
      const names = literalNames(node.arguments[0]);
      if (names) directSites.push(controlSite(loaded, node, context, names, parameters));
      else {
        dynamicRegisterControlSites.push({
          path: repoPath(loaded.file),
          line: lineOf(node),
          sourceArguments: node.arguments.map((argument) => loaded.text.slice(argument.start, argument.end)),
        });
        const matrix = matrixForCall(loaded, node, context, parameters);
        if (matrix) matrixCandidates.push(matrix);
      }
    } else if (node.callee.name === 'registerMultiControl') {
      const names = literalNames(node.arguments[0]);
      const maxControls = node.arguments[1]?.type === 'Literal' && Number.isInteger(node.arguments[1].value) ? node.arguments[1].value : null;
      if (!names || maxControls === null) return;
      const group = {
        path: repoPath(loaded.file),
        line: lineOf(node),
        siteSymbol: 'registerMultiControl',
        names,
        maxControls,
        aliases: node.arguments.slice(2).map(stringLiteral).filter((value) => value !== null),
        formalParams: parameters.wrapperParams,
        publicParams: parameters.publicParams,
        rawParamTags: jsdocParamTags(loaded.comments, loaded.text, context.statementStart),
      };
      group.expansions = multiExpansions(group, parameters);
      multiGroups.push(group);
    }
  });

  const matrix = matrixCandidates[0] ?? {
    path: repoPath(loaded.file),
    line: 0,
    loopRanges: [],
    templateArguments: [],
    expansionCount: 0,
    expansions: [],
  };
  const concreteActions = [
    ...directSites,
    ...multiGroups.flatMap((group) =>
      group.expansions.map((entry) => ({
        ...entry,
        path: group.path,
        line: group.line,
        sourceGroup: group.names.join(','),
        formalParams: group.formalParams,
        publicParams: group.publicParams,
        rawParamTags: group.rawParamTags,
      })),
    ),
    ...matrix.expansions,
  ].sort((a, b) => a.path.localeCompare(b.path) || a.line - b.line || a.canonical.localeCompare(b.canonical));
  const registrations = new Map();
  for (const action of concreteActions) {
    for (const spelling of action.spellings) {
      const entries = registrations.get(spelling) ?? [];
      entries.push({ path: action.path, line: action.line, canonical: action.canonical });
      registrations.set(spelling, entries);
    }
  }
  const canonicalNames = new Set(concreteActions.map((action) => action.canonical));
  const uniqueSpellings = new Set(registrations.keys());
  const collisions = [...registrations.entries()]
    .filter(([, entries]) => new Set(entries.map((entry) => entry.canonical)).size > 1)
    .map(([spelling, entries]) => ({
      spelling,
      targets: [...new Set(entries.map((entry) => entry.canonical))],
      registrations: entries,
      finalCanonical: entries.at(-1).canonical,
    }));
  const rawParamTagCount =
    directSites.reduce((count, site) => count + site.rawParamTags.length, 0) +
    multiGroups.reduce((count, group) => count + group.rawParamTags.length, 0);
  const sitesWithParamTags =
    directSites.filter((site) => site.rawParamTags.length > 0).length +
    multiGroups.filter((group) => group.rawParamTags.length > 0).length;
  return {
    path: repoPath(loaded.file),
    registerControlCallExpressions,
    directLiteralSites: directSites.length,
    dynamicRegisterControlSites,
    registerMultiControlGroups: multiGroups.length,
    multiExpansionCount: multiGroups.reduce((count, group) => count + group.expansions.length, 0),
    matrix,
    formalParameterSource: parameters,
    directSites,
    multiGroups,
    concreteRegistrationActions: concreteActions.length,
    rawSpellingOccurrences: concreteActions.reduce((count, action) => count + action.spellings.length, 0),
    uniqueCanonicalNames: canonicalNames.size,
    uniqueSpellingCount: uniqueSpellings.size,
    aliasOnlyUniqueSpellingCount: [...uniqueSpellings].filter((spelling) => !canonicalNames.has(spelling)).length,
    repeatedSpellingOccurrences: concreteActions.reduce((count, action) => count + action.spellings.length, 0) - uniqueSpellings.size,
    rawParamTagCount,
    sitesWithParamTags,
    collisions,
  };
}

function resolveRelative(from, specifier) {
  if (!specifier.startsWith('.')) return null;
  const base = resolve(dirname(from), specifier);
  const candidates = [base];
  if (!extname(base)) candidates.push(`${base}.mjs`, `${base}.js`, `${base}.json`);
  candidates.push(resolve(base, 'index.mjs'), resolve(base, 'index.js'));
  const file = candidates.find((candidate) => existsSync(candidate) && statSync(candidate).isFile());
  if (!file) throw new Error(`Cannot resolve ${specifier} from ${repoPath(from)}`);
  return file;
}

function exportedBindingNames(pattern, text) {
  if (!pattern) return [];
  if (pattern.type === 'Identifier') return [pattern.name];
  if (pattern.type === 'AssignmentPattern') return exportedBindingNames(pattern.left, text);
  if (pattern.type === 'RestElement') return exportedBindingNames(pattern.argument, text);
  if (pattern.type === 'ObjectPattern') {
    return pattern.properties.flatMap((property) =>
      property.type === 'Property' ? exportedBindingNames(property.value, text) : exportedBindingNames(property.argument, text),
    );
  }
  if (pattern.type === 'ArrayPattern') return pattern.elements.flatMap((element) => exportedBindingNames(element, text));
  return [text.slice(pattern.start, pattern.end)];
}

async function exportsOf(file, stack = []) {
  if (stack.includes(file)) throw new Error(`Cyclic export graph: ${[...stack, file].map(repoPath).join(' -> ')}`);
  const loaded = await loadModule(file);
  const explicit = new Set();
  const stars = [];
  for (const node of loaded.ast.body) {
    if (node.type === 'ExportNamedDeclaration') {
      if (node.declaration) {
        const declaration = node.declaration;
        if (declaration.type === 'VariableDeclaration') {
          for (const item of declaration.declarations) {
            for (const name of exportedBindingNames(item.id, loaded.text)) explicit.add(name);
          }
        } else if (declaration.id) {
          explicit.add(declaration.id.name);
        }
      }
      if (node.specifiers?.length) {
        for (const specifier of node.specifiers) explicit.add(specifier.exported.name ?? specifier.exported.value);
      }
      if (node.source && !node.specifiers?.length) {
        const target = resolveRelative(loaded.file, node.source.value);
        if (target) stars.push(target);
      }
    } else if (node.type === 'ExportDefaultDeclaration') {
      explicit.add('default');
    } else if (node.type === 'ExportAllDeclaration') {
      if (node.exported) explicit.add(node.exported.name ?? node.exported.value);
      else {
        const target = resolveRelative(loaded.file, node.source.value);
        if (target) stars.push(target);
      }
    }
  }
  const starSets = await Promise.all(stars.map((target) => exportsOf(target, [...stack, file])));
  const starCounts = new Map();
  for (const names of starSets) {
    for (const name of names) {
      if (name === 'default') continue;
      starCounts.set(name, (starCounts.get(name) ?? 0) + 1);
    }
  }
  for (const [name, count] of starCounts) if (count === 1 && !explicit.has(name)) explicit.add(name);
  return [...explicit].sort();
}

function numbersFromReports(audit, exportsReport) {
  return {
    pattern: {
      rawRegisterCallSites: audit?.pattern?.rawRegisterCallSites,
      literalRegisterSites: audit?.pattern?.literalRegisterSites,
      stepRegisterSites: audit?.pattern?.stepRegisterSites?.length,
      dynamicHelperSites: audit?.pattern?.dynamicHelperSites?.length,
    },
    controls: {
      registerControlCallExpressions: audit?.controls?.registerControlCallExpressions,
      directLiteralSites: audit?.controls?.directLiteralSites,
      registerMultiControlGroups: audit?.controls?.registerMultiControlGroups,
      matrixExpansionCount: audit?.controls?.matrix?.expansionCount,
    },
    exports: Object.fromEntries(exportPackages.map((name) => [name, exportsReport?.[name]?.length ?? exportsReport?.packages?.[name]?.count])),
  };
}

function compareNumbers(label, actual, expected, comparisons, mismatches) {
  if (expected === undefined || expected === null) {
    comparisons.push({ label, status: 'unavailable', actual });
    return;
  }
  const match = actual === expected;
  comparisons.push({ label, status: match ? 'match' : 'mismatch', actual, expected });
  if (!match) mismatches.push({ label, actual, expected });
}

function compareReport(label, actual, expected, comparisons, mismatches) {
  for (const [section, values] of Object.entries(expected)) {
    for (const [key, value] of Object.entries(values)) compareNumbers(`${label}.${section}.${key}`, actual?.[section]?.[key], value, comparisons, mismatches);
  }
}

function compareSourceHashes(actual, existing, comparisons, mismatches) {
  const oldHashes = new Map(
    Object.entries(existing?.sourceSha256 ?? {}).map(([file, value]) => {
      const marker = file.replaceAll('\\', '/').indexOf('vendor/strudel/');
      return [marker >= 0 ? file.replaceAll('\\', '/').slice(marker) : file.replaceAll('\\', '/'), value];
    }),
  );
  for (const [file, value] of Object.entries(actual)) {
    if (!oldHashes.has(file)) continue;
    compareNumbers(`existing.sourceSha256.${file}`, value, oldHashes.get(file), comparisons, mismatches);
  }
}

async function readJsonIfPresent(file) {
  try {
    return JSON.parse(await readFile(file, 'utf8'));
  } catch (error) {
    if (error.code === 'ENOENT') return null;
    throw error;
  }
}

async function main() {
  const outputDir = outputDirFromArgs(process.argv.slice(2));
  const existingAuditPath = resolve(repoRoot, 'build', 'm1', 'strudel-api-sites.json');
  const existingExportsPath = resolve(repoRoot, 'build', 'm1', 'api-exports.json');
  const [existingAudit, existingExports, pattern, controls] = await Promise.all([
    readJsonIfPresent(existingAuditPath),
    readJsonIfPresent(existingExportsPath),
    auditPattern(),
    auditControls(),
  ]);

  const packageNames = {};
  for (const packageName of exportPackages) {
    const entrypoint = resolve(vendorRoot, 'packages', packageName, 'index.mjs');
    packageNames[packageName] = {
      entrypoint: repoPath(entrypoint),
      names: await exportsOf(entrypoint),
    };
  }
  const exportSourceSha256 = Object.fromEntries(
    [...sourceHashes.entries()]
      .filter(([file]) => exportPackages.some((name) => file.startsWith(`vendor/strudel/packages/${name}/`)))
      .sort(([a], [b]) => a.localeCompare(b)),
  );
  const auditSourceSha256 = Object.fromEntries(
    patternFiles.map((file) => [repoPath(file), sourceHashes.get(repoPath(file))]).sort(([a], [b]) => a.localeCompare(b)),
  );

  const auditReport = {
    evidenceType: 'read-only static source inventory',
    sourcePin,
    parser: 'Acorn from web/node_modules/acorn',
    derivationNotes: [
      'Parsed pinned Strudel source with Acorn; source was never executed.',
      'All report paths and sourceSha256 keys are repository-relative POSIX paths.',
      'Pattern registration counts cover register() calls; stepRegister() sites are reported separately.',
      'Control totals include direct sites, registerMultiControl expansions, and the 9-by-9 FM matrix.',
      'Package export totals follow the static export graph from each pinned package index.mjs.',
      'Existing build/m1 reports are read for comparison only and are never overwritten.',
    ],
    sourceSha256: auditSourceSha256,
    pattern,
    controls,
  };
  const packageExportReport = {
    evidenceType: 'read-only static package export inventory',
    sourcePin,
    parser: 'Acorn from web/node_modules/acorn',
    sourceSha256: exportSourceSha256,
    packages: Object.fromEntries(
      exportPackages.map((name) => [name, { entrypoint: packageNames[name].entrypoint, count: packageNames[name].names.length, exports: packageNames[name].names }]),
    ),
    totals: exportPackages.reduce((total, name) => total + packageNames[name].names.length, 0),
  };

  const derived = numbersFromReports(auditReport, Object.fromEntries(exportPackages.map((name) => [name, packageNames[name].names])));
  const comparisons = [];
  const mismatches = [];
  compareReport('providedEvidence', derived, expectedEvidence, comparisons, mismatches);
  if (existingAudit || existingExports) {
    compareReport('existingReports', derived, numbersFromReports(existingAudit, existingExports), comparisons, mismatches);
    compareSourceHashes(auditReport.sourceSha256, existingAudit, comparisons, mismatches);
  } else {
    comparisons.push({ label: 'existingReports', status: 'unavailable' });
  }

  await mkdir(outputDir, { recursive: true });
  const auditOutput = resolve(outputDir, 'strudel-source-audit.json');
  const exportsOutput = resolve(outputDir, 'strudel-package-exports.json');
  await writeFile(auditOutput, `${JSON.stringify(auditReport, null, 2)}\n`, 'utf8');
  await writeFile(exportsOutput, `${JSON.stringify(packageExportReport, null, 2)}\n`, 'utf8');

  console.log(
    JSON.stringify(
      {
        outputs: [repoPath(auditOutput), repoPath(exportsOutput)],
        derived,
        comparisons,
        mismatches,
        existingReportsWritten: false,
      },
      null,
      2,
    ),
  );
  if (mismatches.length) process.exitCode = 1;
}

main().catch((error) => {
  console.error(error instanceof Error ? error.stack || error.message : String(error));
  process.exitCode = 1;
});
