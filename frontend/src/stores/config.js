/**
 * Store: config — config.json приложения, полученный через GET /api/config.
 *
 * Фронтенду нужны из него: порт/путь WebSocket (ws.*), размер окна модели
 * (llm.n_ctx — для метрики заполнения контекста), флаг vision (можно ли
 * прикреплять картинки) и название/версия приложения для шапки.
 */
import { computed, ref } from 'vue';
import { defineStore } from 'pinia';
import { ApiClient } from '../api/client.js';
import { debug } from '../debug.js';

const api = new ApiClient();

/** true, если фронтенд запущен на Vite dev-сервере (там /ws проксируется). */
function isDevServer() {
  try {
    return Boolean(import.meta.env?.DEV);
  } catch (_) {
    return false;
  }
}

/**
 * Вычисляет адрес WebSocket.
 * Приоритет:
 *   1. window.__SHAM_WS_URL__ — явное переопределение (reverse proxy и т.п.)
 *   2. dev-сервер Vite: тот же хост, путь /ws (прокси в vite.config.js)
 *   3. config.json: ws.port + ws.path на текущем hostname (production:
 *      статику отдаёт HttpServer на http.port, а WS слушает отдельный порт)
 */
export function resolveWsUrl(cfg) {
  if (typeof window === 'undefined') return null;
  if (window.__SHAM_WS_URL__) return String(window.__SHAM_WS_URL__);

  const loc = window.location;
  const scheme = loc.protocol === 'https:' ? 'wss' : 'ws';

  if (isDevServer()) return `${scheme}://${loc.host}/ws`;

  const ws = cfg?.ws ?? {};
  const port = Number(ws.port);
  const path = ws.path && ws.path.startsWith('/') ? ws.path : '/ws';
  if (!port || String(port) === (loc.port || (loc.protocol === 'https:' ? '443' : '80'))) {
    return `${scheme}://${loc.host}${path}`;
  }
  return `${scheme}://${loc.hostname}:${port}${path}`;
}

export const useConfigStore = defineStore('config', () => {
  const config = ref(null);
  const loaded = ref(false);
  const error = ref(null);

  const app = computed(() => config.value?.app ?? {});
  const llm = computed(() => config.value?.llm ?? {});
  const nCtx = computed(() => Number(llm.value.n_ctx) || 0);
  const vision = computed(() => llm.value.vision !== false);
  const appName = computed(() => app.value.name || 'Smart Hammer');
  const appVersion = computed(() => app.value.version || '');

  const wsUrl = computed(() => resolveWsUrl(config.value));

  async function load() {
    try {
      config.value = await api.get('/config');
      error.value = null;
    } catch (e) {
      debug('ConfigStore', 'load failed', e?.message);
      error.value = e;
      config.value = null;
    } finally {
      loaded.value = true;
    }
    return config.value;
  }

  // --- Рабочая директория агента (GET/POST /api/working-directory) ---
  const cwd = ref('');
  const cwdSaving = ref(false);

  async function loadCwd() {
    try {
      const data = await api.get('/working-directory');
      cwd.value = data?.cwd ?? '';
    } catch (e) {
      debug('ConfigStore', 'loadCwd failed', e?.message);
    }
    return cwd.value;
  }

  async function setCwd(path) {
    cwdSaving.value = true;
    try {
      const data = await api.post('/working-directory', { path });
      if (data?.ok) cwd.value = data.cwd ?? path;
      return Boolean(data?.ok);
    } finally {
      cwdSaving.value = false;
    }
  }

  return {
    config, loaded, error,
    app, llm, nCtx, vision, appName, appVersion, wsUrl,
    load,
    cwd, cwdSaving, loadCwd, setCwd,
  };
});
