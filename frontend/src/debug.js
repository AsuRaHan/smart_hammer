/**
 * Отладочный логгер фронтенда с переключением на лету.
 *
 * По умолчанию вывод выключен. Включить:
 *   - window.__SHamDebug = true  (в консоли до или после загрузки)
 *   - localStorage.setItem('sham.debug', '1')
 *   - в URL: ?debug=1
 */

const state = {
  enabled: detectEnabled(),
};

function detectEnabled() {
  if (typeof window === 'undefined') return false;
  try {
    if (window.__SHamDebug === true) return true;
    if (window.__SHamDebug === false) return false;
    if (localStorage.getItem('sham.debug') === '1') return true;
    return new URLSearchParams(window.location.search).get('debug') === '1';
  } catch (_) {
    return false;
  }
}

export function setDebugEnabled(val) {
  state.enabled = Boolean(val);
  if (typeof window !== 'undefined') {
    window.__SHamDebug = state.enabled;
  }
}

export function isDebugEnabled() {
  return state.enabled;
}

function timestamp() {
  const d = new Date();
  return d.toTimeString().split(' ')[0] + '.' + String(d.getMilliseconds()).padStart(3, '0');
}

function fmt(value) {
  if (value === undefined || value === null) return '<null>';
  if (typeof value === 'object' && !Array.isArray(value)) {
    try { return JSON.stringify(value); } catch { return String(value); }
  }
  if (Array.isArray(value)) {
    return '[' + value.map(fmt).join(', ') + ']';
  }
  return String(value);
}

export function debug(tag, ...args) {
  if (!state.enabled) return;
  console.debug(`[${timestamp()}][${tag}] ` + args.map(fmt).join(' '));
}

export function debugObj(tag, obj) {
  if (!state.enabled) return;
  console.debug(`[${timestamp()}][${tag}]`, fmt(obj));
}

export function enableDebug() {
  setDebugEnabled(true);
}

export function disableDebug() {
  setDebugEnabled(false);
}
