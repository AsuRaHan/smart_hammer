/**
 * API-слой SHam.
 *
 * Соответствует принципу Dependency Inversion: класс ApiClient зависит только от
 * интерфейса HTTP-методов (get/post/patch/delete), а высокоуровневый код зависит
 * от этого интерфейса, а не от конкретной реализации fetch.
 *
 * Бэкенд: HTTP на 8090 (root web/), эндпоинты /api/health, /api/config,
 * /api/tools, /api/chats, /api/folders, /api/working-directory.
 */

import { debug, debugObj } from '../debug.js';

export class ApiClient {
  /**
   * @param {Object} opts
   * @param {string} [opts.baseUrl='/api'] - базовый путь API.
   * @param {function(): string} [opts.getToken] - функция получения токена (опционально).
   */
  constructor({ baseUrl = '/api', getToken } = {}) {
    this.baseUrl = baseUrl.replace(/\/+$/, '');
    this.getToken = getToken;
  }

  async request(method, path, body, params) {
    const url = this.baseUrl + (path.startsWith('/') ? path : '/' + path);
    const headers = { 'Content-Type': 'application/json' };
    if (this.getToken) {
      const token = this.getToken();
      if (token) headers['Authorization'] = `Bearer ${token}`;
    }

    const options = { method, headers };
    if (body !== undefined) {
      options.body = JSON.stringify(body);
    }
    if (params) {
      const qs = new URLSearchParams(params).toString();
      const sep = url.includes('?') ? '&' : '?';
      const full = url + sep + qs;
      debug('ApiClient.request', method, full, 'headers=', headers, 'body=', body === undefined ? undefined : body && typeof body === 'object' ? JSON.stringify(body).slice(0, 200) : String(body));
      const res = await fetch(full, options);
      debug('ApiClient.response', method, full, 'status=', res.status, 'ok=', res.ok);
      if (!res.ok) {
        const text = await res.text().catch(() => '');
        debug('ApiClient.error', method, full, 'status=', res.status, 'body=', text.slice(0, 500));
        throw new Error(`API ${method} ${full} -> ${res.status} ${text}`);
      }
      const ct = res.headers.get('content-type') ?? '';
      if (ct.includes('application/json')) {
        return res.json();
      }
      return res.text();
    }

    debug('ApiClient.request', method, url, 'headers=', headers, 'body=', body === undefined ? undefined : body && typeof body === 'object' ? JSON.stringify(body).slice(0, 200) : String(body));
    const res = await fetch(url, options);
    debug('ApiClient.response', method, url, 'status=', res.status, 'ok=', res.ok);
    if (!res.ok) {
      const text = await res.text().catch(() => '');
      debug('ApiClient.error', method, url, 'status=', res.status, 'body=', text.slice(0, 500));
      throw new Error(`API ${method} ${url} -> ${res.status} ${text}`);
    }
    const ct = res.headers.get('content-type') ?? '';
    if (ct.includes('application/json')) {
      return res.json();
    }
    return res.text();
  }

  get(path, params)   { return this.request('GET', path, undefined, params); }
  post(path, body, params) { return this.request('POST', path, body, params); }
  patch(path, body, params) { return this.request('PATCH', path, body, params); }
  del(path, params)   { return this.request('DELETE', path, undefined, params); }
}
