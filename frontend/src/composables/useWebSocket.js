/**
 * Composable: useWebSocket.
 *
 * Управление соединением с бэкендом по WebSocket.
 * Подключается к бэкенду по умолчанию на ws://<hostname>:8091/ws.
 *
 * Соответствует принципам:
 * - Single Responsibility: управление соединением.
 * - Dependency Inversion: внешний код зависит от this API, а не от internals.
 */
import { ref, onUnmounted, readonly } from 'vue';
import { debug } from '../debug.js';

const DEFAULT_PORT = 8091;
const DEFAULT_PATH = '/ws';

/**
 * @param {string} [url] - полный URL WebSocket. Если не указан, строится по hostname.
 * @param {Object} [options]
 * @param {number} [options.reconnectDelay=1000] - начальная задержка переподключения.
 * @param {number} [options.maxReconnectDelay=15000] - максимальная задержка.
 * @param {Function} [options.onOpen] - callback при открытии.
 * @param {Function} [options.onMessage] - callback при получении JSON.
 * @param {Function} [options.onError] - callback при ошибке.
 * @param {Function} [options.onClose] - callback при закрытии.
 * @returns {Object} { ws, status, send, reconnect, close }
 */
export function useWebSocket(url, options = {}) {
  const reconnectDelay = options.reconnectDelay ?? 1000;
  const maxReconnectDelay = options.maxReconnectDelay ?? 15000;
  const onOpen = options.onOpen;
  const onMessage = options.onMessage;
  const onError = options.onError;
  const onClose = options.onClose;

  const wsConfig = options.configStore ?? (options.configStore);
  const ws = ref(null);
  const status = ref('disconnected'); // 'connecting' | 'open' | 'closed' | 'error'
  let reconnectTimer = null;
  let currentUrl = null;

  function buildUrl() {
    if (url) {
      currentUrl = url;
      return url;
    }
    if (wsConfig?.wsUrl?.value) {
      currentUrl = wsConfig.wsUrl.value;
      return currentUrl;
    }
    currentUrl = `ws://${window.location.hostname}:${DEFAULT_PORT}${DEFAULT_PATH}`;
    return currentUrl;
  }

  function scheduleReconnect() {
    if (reconnectTimer) return;
    status.value = 'connecting';
    debug('useWebSocket', 'scheduleReconnect delay=', reconnectDelay);
    reconnectTimer = setTimeout(() => {
      reconnectTimer = null;
      connect();
    }, reconnectDelay);
  }

  function connect() {
    if (status.value === 'open') return;
    const u = buildUrl();
    if (!u) {
      debug('useWebSocket', 'no url, cannot connect');
      return;
    }
    currentUrl = u;
    debug('useWebSocket', 'connecting to', u);
    try {
      const socket = new WebSocket(u);
      ws.value = socket;

      socket.onopen = () => {
        status.value = 'open';
        reconnectTimer = null;
        debug('useWebSocket', 'opened', u);
        onOpen?.();
      };
      socket.onmessage = (event) => {
        let data;
        try {
          data = JSON.parse(event.data);
        } catch {
          data = { type: 'raw', payload: event.data };
        }
        debug('useWebSocket', 'message', data);
        onMessage?.(data);
      };
      socket.onerror = (event) => {
        status.value = 'error';
        debug('useWebSocket', 'error', event);
        onError?.(event);
      };
      socket.onclose = (event) => {
        status.value = 'closed';
        ws.value = null;
        debug('useWebSocket', 'closed', event);
        onClose?.(event);
        scheduleReconnect();
      };
    } catch (err) {
      status.value = 'error';
      debug('useWebSocket', 'connect throw', err);
      onError?.(err);
      scheduleReconnect();
    }
  }

  function send(payload) {
    if (status.value !== 'open' || !ws.value) {
      debug('useWebSocket', 'send failed: not connected', payload);
      console.warn('[useWebSocket] send failed: not connected');
      return false;
    }
    const sent = JSON.stringify(payload);
    debug('useWebSocket', 'send', sent);
    ws.value.send(sent);
    return true;
  }

  function close() {
    if (reconnectTimer) {
      clearTimeout(reconnectTimer);
      reconnectTimer = null;
    }
    ws.value?.close();
    ws.value = null;
    status.value = 'closed';
  }

  // Автоматическое подключение при создании composable.
  connect();

  onUnmounted(() => {
    close();
  });

  return {
    ws: readonly(ws),
    status: readonly(status),
    send,
    reconnect: connect,
    close,
  };
}
