/**
 * Debug logger with runtime toggle.
 *
 * All debug output in the frontend goes through this module.
 * Set DEBUG_ENABLED = false to completely silence debug output.
 * Toggle at runtime: window.__SHamDebug = true|false
 */

const state = {
  enabled: typeof window !== 'undefined' ? (window.__SHamDebug !== false) : true,
};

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
  const msg = '[DEBUG][' + tag + '] ' + args.map(fmt).join(' ');
  console.debug(msg);
}

export function debugObj(tag, obj) {
  if (!state.enabled) return;
  console.debug('[DEBUG][' + tag + ']', fmt(obj));
}

export function enableDebug() {
  setDebugEnabled(true);
}

export function disableDebug() {
  setDebugEnabled(false);
}
