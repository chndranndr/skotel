import { initEditor } from '../../vendor/strudel/packages/codemirror/codemirror.mjs';

const DEFAULT_SOURCE = '$: note("c4 e4 g4").s("sine")';
const bridge = typeof window !== 'undefined' ? window.Skotel : undefined;
const editorRoot = document.querySelector('#editor');
const errorOutput = document.querySelector('#error');
const stateOutput = document.querySelector('#state');
let editor;

function parseBridgeResult(raw) {
  if (typeof raw !== 'string') return raw;
  try {
    return JSON.parse(raw);
  } catch {
    return { ok: false, error: 'Android bridge returned invalid JSON' };
  }
}

function setError(message = '') {
  errorOutput.textContent = message;
  errorOutput.hidden = !message;
}

function setState(result, fallback = 'Paused') {
  if (!result || typeof result !== 'object') {
    stateOutput.textContent = fallback;
    return;
  }
  if (result.error) setError(result.error);
  if (typeof result.playing === 'boolean') {
    stateOutput.textContent = `${result.playing ? 'Playing' : 'Paused'} · cycle ${Number(result.cycle ?? 0).toFixed(3)}`;
  } else if (result.ok) {
    stateOutput.textContent = `Ready · cps ${Number(result.cps ?? 0.5).toFixed(3)}`;
  }
}

function requireBridge() {
  if (!bridge) {
    setError('Android bridge required for playback.');
    setState(undefined, 'Android required');
    return false;
  }
  return true;
}

function callBridge(name, ...args) {
  if (!requireBridge() || typeof bridge[name] !== 'function') return undefined;
  try {
    return parseBridgeResult(bridge[name](...args));
  } catch (error) {
    const result = { ok: false, error: error instanceof Error ? error.message : String(error) };
    setState(result);
    return result;
  }
}

function source() {
  return editor?.state.doc.toString() ?? '';
}

function saveDraft() {
  if (bridge && typeof bridge.saveDraft === 'function') {
    try {
      bridge.saveDraft(source());
    } catch (error) {
      setError(error instanceof Error ? error.message : String(error));
    }
  }
}

function update() {
  const current = source();
  saveDraft();
  const result = callBridge('update', current);
  if (result) {
    setError(result.ok ? '' : result.error || 'Update failed');
    setState(result);
  }
  return Boolean(result?.ok);
}

function play() {
  const current = source();
  saveDraft();
  const result = callBridge('play', current);
  if (result) {
    setError(result.ok ? '' : result.error || 'Play failed');
    setState(result);
  }
  return Boolean(result?.ok);
}

function pause() {
  const result = callBridge('pause');
  if (result) {
    setError(result.ok ? '' : result.error || 'Pause failed');
    setState(result);
  }
  return Boolean(result?.ok);
}

function pollStatus() {
  if (!bridge || typeof bridge.status !== 'function') return;
  const result = callBridge('status');
  if (!result) return;
  if (result.error) {
    setError(result.error);
  } else if (result.ok !== false) {
    setError('');
  }
  setState(result, result.playing ? 'Playing' : 'Paused');
}

const loaded = callBridge('load');
const initialSource = typeof loaded?.draft === 'string' ? loaded.draft : DEFAULT_SOURCE;

editor = initEditor({
  initialCode: initialSource,
  root: editorRoot,
  onChange: (viewUpdate) => {
    if (viewUpdate.docChanged) saveDraft();
  },
  onEvaluate: update,
  onStop: pause,
});

document.querySelector('#play').addEventListener('click', play);
document.querySelector('#update').addEventListener('click', update);
document.querySelector('#pause').addEventListener('click', pause);

if (loaded) {
  setError(loaded.error || '');
  setState(loaded, loaded.playing ? 'Playing' : 'Paused');
} else if (!bridge) {
  setError('Android bridge required for playback.');
  setState(undefined, 'Android required');
}

if (bridge && typeof bridge.status === 'function') {
  window.setInterval(pollStatus, 250);
}
