/**
 * Composable: useWebSocket — соединение с бэкендом SHam.
 *
 * Адрес вычисляется функцией getUrl() (см. stores/config.js → resolveWsUrl):
 * на dev-сервере Vite это тот же хост с путём /ws (прокси), в production —
 * отдельный порт из config.json (ws.port, по умолчанию 8091).
 *
 * Переподключение с экспоненциальной паузой (1 с → 15 с), ping каждые 25 с
 * (сервер отвечает pong); если 60 с нет ни одного кадра — пересоединяемся.
 */
import { onUnmounted, readonly, ref } from 'vue';
import { debug } from '../debug.js';

const PING_INTERVAL_MS = 25000;
const DEAD_AFTER_MS = 60000;
const MIN_DELAY_MS = 1000;
const MAX_DELAY_MS = 15000;

/**
 * @param {Object} options
 * @param {() => (string|null)} options.getUrl
 * @param {(msg: object) => void} [options.onMessage]
 * @param {() => void} [options.onOpen]
 * @param {() => void} [options.onClose]
 * @param {() => void} [options.onReconnect]  — перед повторным подключением
 * @param {boolean} [options.autoConnect=true]
 */
export function useWebSocket(options) {
  const {
    getUrl,
    onMessage,
    onOpen,
    onClose,
    onReconnect,
    autoConnect = true,
  } = options ?? {};

  const status = ref('disconnected'); // 'connecting' | 'open' | 'closed' | 'disconnected'
  const url = ref('');
  let socket = null;
  let reconnectTimer = null;
  let pingTimer = null;
  let delay = MIN_DELAY_MS;
  let lastFrameAt = 0;
  let manualClose = false;

  function clearTimers() {
    if (reconnectTimer) { clearTimeout(reconnectTimer); reconnectTimer = null; }
    if (pingTimer) { clearInterval(pingTimer); pingTimer = null; }
  }

  function scheduleReconnect() {
    if (reconnectTimer || manualClose) return;
    status.value = 'closed';
    reconnectTimer = setTimeout(() => {
      reconnectTimer = null;
      onReconnect?.();
      connect();
    }, delay);
    delay = Math.min(Math.round(delay * 1.7), MAX_DELAY_MS);
  }

  function connect() {
    if (socket && (socket.readyState === WebSocket.OPEN || socket.readyState === WebSocket.CONNECTING)) return;
    const target = getUrl?.() ?? null;
    if (!target) {
      debug('useWebSocket', 'no url — waiting for config');
      scheduleReconnect();
      return;
    }
    url.value = target;
    status.value = 'connecting';
    let ws;
    try {
      ws = new WebSocket(target);
    } catch (err) {
      debug('useWebSocket', 'constructor failed', err?.message);
      scheduleReconnect();
      return;
    }
    socket = ws;
    lastFrameAt = Date.now();

    ws.onopen = () => {
      status.value = 'open';
      delay = MIN_DELAY_MS;
      debug('useWebSocket', 'open', target);
      startPing();
      onOpen?.();
    };

    ws.onmessage = (event) => {
      lastFrameAt = Date.now();
      let data;
      try {
        data = JSON.parse(event.data);
      } catch (_) {
        data = { type: 'raw', payload: { text: event.data } };
      }
      if (data?.type === 'pong') return;
      onMessage?.(data);
    };

    ws.onerror = (event) => {
      debug('useWebSocket', 'error', event?.type);
    };

    ws.onclose = () => {
      if (socket === ws) socket = null;
      if (pingTimer) { clearInterval(pingTimer); pingTimer = null; }
      debug('useWebSocket', 'closed', target);
      if (!manualClose) status.value = 'closed';
      onClose?.();
      scheduleReconnect();
    };
  }

  function startPing() {
    if (pingTimer) clearInterval(pingTimer);
    pingTimer = setInterval(() => {
      if (Date.now() - lastFrameAt > DEAD_AFTER_MS) {
        debug('useWebSocket', 'no frames for', DEAD_AFTER_MS, 'ms — reconnecting');
        socket?.close();
        return;
      }
      send({ type: 'ping', payload: {} });
    }, PING_INTERVAL_MS);
  }

  /** Отправляет JSON. Возвращает false, если соединение не установлено. */
  function send(payload) {
    if (!socket || socket.readyState !== WebSocket.OPEN) return false;
    try {
      socket.send(JSON.stringify(payload));
      return true;
    } catch (err) {
      debug('useWebSocket', 'send failed', err?.message);
      return false;
    }
  }

  function close() {
    manualClose = true;
    clearTimers();
    socket?.close();
    socket = null;
    status.value = 'disconnected';
  }

  function reconnect() {
    manualClose = false;
    delay = MIN_DELAY_MS;
    socket?.close();
    clearTimers();
    connect();
  }

  if (autoConnect && typeof window !== 'undefined') {
    // Адрес мог ещё не быть известен (конфиг грузится асинхронно) — connect()
    // при отсутствии url сам запланирует повторную попытку.
    connect();
  }

  onUnmounted(() => close());

  return {
    status: readonly(status),
    url: readonly(url),
    send,
    connect,
    reconnect,
    close,
  };
}
