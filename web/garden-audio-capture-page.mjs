import * as core from '@strudel/core';
import * as mini from '@strudel/mini';
import * as transpilerModule from '@strudel/transpiler';
import { renderPatternAudio, samples } from '@strudel/webaudio';

const button = document.querySelector('#capture');
const status = document.querySelector('#status');
const browserErrors = [];
window.addEventListener('error', (event) => browserErrors.push({ stage: 'window.error', message: event.message }));
window.addEventListener('unhandledrejection', (event) => browserErrors.push({
  stage: 'unhandledrejection',
  message: event.reason instanceof Error ? event.reason.message : String(event.reason),
}));

const captureId = crypto.randomUUID();
const requestedCaseId = new URLSearchParams(location.search).get('case');
const caseId = requestedCaseId === 't04' || requestedCaseId === 't05' ? requestedCaseId : 't03';
let captureSaved = false;
let pendingReport = null;

function errorMessage(error) {
  return error instanceof Error ? error.message : String(error);
}

async function postReport(report) {
  const response = await fetch('/__skotel/capture-report', {
    method: 'POST',
    headers: { 'content-type': 'application/json', 'x-skotel-capture-id': captureId, 'x-skotel-case': caseId },
    body: JSON.stringify(report),
  });
  const body = await response.json().catch(() => null);
  if (!response.ok) throw new Error(body?.error ?? `capture report save failed (${response.status})`);
  return body;
}

async function saveReport(report) {
  button.disabled = true;
  try {
    const saved = await postReport(report);
    captureSaved = true;
    pendingReport = null;
    status.textContent = `${report.status === 'ok' ? 'Capture complete' : 'Capture recorded with failures'}\n${saved.reportPath}`;
  } catch (error) {
    const message = errorMessage(error);
    status.textContent = [
      `Capture failed: report save failed: ${message}`,
      ...(report.audio?.file ? [`WAV saved: ${report.audio.file}`] : []),
      'Click Capture again to retry saving this report without rerunning capture.',
    ].join('\n');
  }
}

async function capture() {
  button.disabled = true;
  browserErrors.length = 0;
  status.textContent = 'Loading local Garden manifest…';
  const config = await fetch(`/__skotel/garden-config?case=${caseId}`).then((response) => {
    if (!response.ok) throw new Error(`Garden config failed (${response.status})`);
    return response.json();
  });
  const sampleFetches = [];
  const sampleLoadFailures = [];
  const sampleDecodeFailures = [];
  const errors = [];
  const strudelLogs = [];
  const strudelErrors = [];
  const originalFetch = window.fetch.bind(window);
  const originalDecode = BaseAudioContext.prototype.decodeAudioData;
  const originalCreateObjectURL = URL.createObjectURL;
  const originalAnchorClick = HTMLAnchorElement.prototype.click;
  let renderedWav = null;
  let session;

  window.fetch = async (input, init) => {
    const requestUrl = new URL(typeof input === 'string' ? input : input.url, location.href);
    if (requestUrl.origin === location.origin && requestUrl.pathname.startsWith('/__skotel/garden-assets/')) {
      const path = decodeURIComponent(requestUrl.pathname.slice('/__skotel/garden-assets/'.length));
      try {
        const response = await originalFetch(input, init);
        sampleFetches.push({ path, ok: response.ok, status: response.status });
        if (!response.ok) sampleLoadFailures.push({ path, error: `HTTP ${response.status}` });
        return response;
      } catch (error) {
        sampleFetches.push({ path, ok: false, error: errorMessage(error) });
        sampleLoadFailures.push({ path, error: errorMessage(error) });
        throw error;
      }
    }
    return originalFetch(input, init);
  };
  BaseAudioContext.prototype.decodeAudioData = function (...args) {
    const result = originalDecode.apply(this, args);
    if (result && typeof result.then === 'function') {
      return result.catch((error) => {
        sampleDecodeFailures.push({ error: errorMessage(error) });
        throw error;
      });
    }
    return result;
  };
  URL.createObjectURL = (blob) => {
    if (blob instanceof Blob && blob.type === 'audio/wav') renderedWav = blob;
    return originalCreateObjectURL.call(URL, blob);
  };
  HTMLAnchorElement.prototype.click = function () {
    if (this.download === `${config.downloadName}.wav`) return;
    return originalAnchorClick.call(this);
  };
  const onStrudelLog = (event) => {
    const detail = event.detail ?? {};
    const entry = {
      message: typeof detail.message === 'string' ? detail.message : String(detail.message ?? ''),
      type: detail.type ?? null,
      data: detail.data ?? null,
    };
    strudelLogs.push(entry);
    if (entry.type === 'error' || /\berror\s*:/i.test(entry.message)) strudelErrors.push(entry);
  };
  document.addEventListener(core.logger.key, onStrudelLog);


  try {
    const sampleMap = Object.fromEntries(
      Object.entries(config.samples).map(([alias, entries]) => [alias, entries.map(({ path }) => path)]),
    );
    await samples(sampleMap, new URL('/__skotel/garden-assets/', location.href).href);
    await core.evalScope(core, mini);
    session = core.repl({
      defaultOutput: () => {},
      getTime: () => 0,
      transpiler: transpilerModule.transpiler,
      onEvalError: (error) => { throw error; },
      setInterval: () => 0,
      clearInterval: () => {},
    });
    session.scheduler.setCps(config.cps);
    const pattern = await session.evaluate(config.source, false);
    if (!pattern || typeof pattern.queryArc !== 'function') throw new Error('pinned Strudel did not produce a pattern');

    status.textContent = 'Rendering pinned Strudel audio…';
    await renderPatternAudio(
      pattern,
      config.cps,
      config.begin,
      config.end,
      config.sampleRate,
      undefined,
      false,
      config.downloadName,
    );
    if (!renderedWav) throw new Error('renderPatternAudio did not produce its WAV download');
  } catch (error) {
    errors.push({ stage: 'render', message: errorMessage(error) });
  } finally {
    session?.stop();
    window.fetch = originalFetch;
    BaseAudioContext.prototype.decodeAudioData = originalDecode;
    URL.createObjectURL = originalCreateObjectURL;
    HTMLAnchorElement.prototype.click = originalAnchorClick;
    document.removeEventListener(core.logger.key, onStrudelLog);
  }

  const defaultVariants = Object.fromEntries(
    ['bd', 'sd', 'hh'].map((alias) => [alias, config.samples[alias][0].path]),
  );
  const loadedPaths = new Set(sampleFetches.filter((sample) => sample.ok).map((sample) => sample.path));
  for (const [alias, path] of Object.entries(defaultVariants)) {
    if (!loadedPaths.has(path)) sampleLoadFailures.push({ alias, path, error: 'expected default first variant was not loaded' });
  }

  const report = {
    schemaVersion: config.schemaVersion,
    status: 'failed',
    capturedAtUtc: new Date().toISOString(),
    input: { caseId, source: config.source, cps: config.cps, begin: config.begin, end: config.end, sampleRate: config.sampleRate },
    browser: {
      userAgent: navigator.userAgent,
      errors: browserErrors,
      strudelLogs,
      strudelErrors,
    },
    sampleLoads: sampleFetches,
    sampleLoadFailures,
    sampleDecodeFailures,
    errors,
    defaultVariants,
    provenance: config.provenance,
    assets: config.samples,
  };

  if (renderedWav) {
    const bytes = new Uint8Array(await renderedWav.arrayBuffer());
    try {
      const audioResponse = await fetch('/__skotel/capture-audio', {
        method: 'POST',
        headers: { 'content-type': 'audio/wav', 'x-skotel-capture-id': captureId, 'x-skotel-case': caseId },
        body: bytes,
      });
      const audio = await audioResponse.json().catch(() => null);
      if (!audioResponse.ok) throw new Error(audio?.error ?? `WAV save failed (${audioResponse.status})`);
      const expectedFrames = (config.end - config.begin) * config.sampleRate / config.cps;
      if (
        !audio?.audio
        || audio.audio.format !== 'PCM'
        || audio.audio.channels !== 2
        || audio.audio.sampleRate !== config.sampleRate
        || audio.audio.frameCount !== expectedFrames
      ) {
        throw new Error('WAV server validation returned inconsistent audio metadata');
      }
      report.audio = {
        ...audio.audio,
        file: audio.file,
        byteLength: audio.byteLength,
        sha256: audio.sha256,
        renderIntervalCycles: { begin: config.begin, end: config.end },
      };
    } catch (error) {
      errors.push({ stage: 'save-audio', message: errorMessage(error) });
    }
  }

  report.status = browserErrors.length || strudelErrors.length || sampleLoadFailures.length || sampleDecodeFailures.length || errors.length
    ? 'failed'
    : 'ok';
  pendingReport = report;
  await saveReport(report);
}

button.addEventListener('click', async () => {
  try {
    await (pendingReport ? saveReport(pendingReport) : capture());
  } catch (error) {
    status.textContent = `Capture failed: ${errorMessage(error)}`;
  } finally {
    button.disabled = captureSaved;
  }
});
