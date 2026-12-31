/**
 * API-слой SHam (HTTP).
 *
 * Бэкенд — HttpServer (src/Systems/HttpServer.cpp): порт из config.json (http.port,
 * по умолчанию 8090), статика из http.root и эндпоинты /api/*.
 * В разработке Vite проксирует /api на бэкенд (см. vite.config.js), в production
 * фронтенд отдаётся тем же HttpServer — поэтому базовый путь всегда относительный.
 *
 * Соответствует принципу Dependency Inversion: высокоуровневый код зависит от этого
 * интерфейса (get/post/patch/del), а не от конкретного fetch.
 */

import { debug } from '../debug.js';

export class ApiError extends Error {
  constructor(message, { status, body, path } = {}) {
    super(message);
    this.name = 'ApiError';
    this.status = status;
    this.body = body;
    this.path = path;
  }
}

export class ApiClient {
  /**
   * @param {Object} opts
   * @param {string} [opts.baseUrl='/api'] - базовый путь API (без завершающего слэша).
   * @param {function(): string} [opts.getToken] - функция получения токена (опционально).
   * @param {number} [opts.timeoutMs=30000] - таймаут запроса; 0 — без таймаута.
   */
  constructor({ baseUrl = '/api', getToken, timeoutMs = 30000 } = {}) {
    this.baseUrl = baseUrl.replace(/\/+$/, '');
    this.getToken = getToken;
    this.timeoutMs = timeoutMs;
  }

  /** Склеивает baseUrl и путь: '/api' + '/chats' → '/api/chats'. */
  url(path, query) {
    let url = this.baseUrl + (path.startsWith('/') ? path : '/' + path);
    if (query && typeof query === 'object') {
      const params = new URLSearchParams();
      for (const [k, v] of Object.entries(query)) {
        if (v === undefined || v === null || v === '') continue;
        params.set(k, String(v));
      }
      const qs = params.toString();
      if (qs) url += (url.includes('?') ? '&' : '?') + qs;
    }
    return url;
  }

  async request(method, path, body, { query } = {}) {
    const url = this.url(path, query);
    const headers = { Accept: 'application/json' };
    if (body !== undefined) headers['Content-Type'] = 'application/json';
    const token = this.getToken?.();
    if (token) headers.Authorization = `Bearer ${token}`;

    const options = { method, headers };
    if (body !== undefined) options.body = JSON.stringify(body);
    const controller = this.timeoutMs > 0 ? new AbortController() : null;
    if (controller) {
      options.signal = controller.signal;
      setTimeout(() => controller.abort(), this.timeoutMs);
    }

    debug('ApiClient', method, url);
    let res;
    try {
      res = await fetch(url, options);
    } catch (err) {
      if (err?.name === 'AbortError') {
        throw new ApiError(`API ${method} ${url} — таймаут ${this.timeoutMs} мс`, { path });
      }
      // Сервер не запущен / сеть — самый частый случай для локального приложения.
      throw new ApiError(
        `Не удалось обратиться к серверу (${method} ${url}). Проверьте, что SHam запущен.`,
        { path, body: err },
      );
    }

    const text = await res.text().catch(() => '');
    if (!res.ok) {
      debug('ApiClient', 'error', res.status, text.slice(0, 300));
      let detail = text;
      try {
        const j = JSON.parse(text);
        detail = j.error || j.message || text;
      } catch (_) { /* не JSON — оставляем как есть */ }
      throw new ApiError(`API ${method} ${url} → ${res.status} ${detail}`.trim(), {
        status: res.status,
        body: text,
        path,
      });
    }

    const ct = res.headers.get('content-type') ?? '';
    if (!ct.includes('application/json')) return text;
    if (!text) return null;
    try {
      return JSON.parse(text);
    } catch (_) {
      return text;
    }
  }

  get(path, query)      { return this.request('GET', path, undefined, { query }); }
  post(path, body, query)   { return this.request('POST', path, body ?? {}, { query }); }
  patch(path, body, query)  { return this.request('PATCH', path, body ?? {}, { query }); }
  del(path, query)      { return this.request('DELETE', path, undefined, { query }); }
}
