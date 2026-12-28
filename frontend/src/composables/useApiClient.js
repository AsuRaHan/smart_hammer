/**
 * Composable: ApiClient.
 *
 * Инкапсулирует создание экземпляра ApiClient с опциональным токеном.
 * Соответствует принципу Single Responsibility: один файл — один ответственность.
 *
 * Возвращает экземпляр ApiClient напрямую (без обёртки в ref), так как
 * ApiClient — чистая сервисная объект, а не реактивное состояние.
 *
 * @param {Object} opts
 * @param {string} [opts.baseUrl='/api'] - базовый путь API. Если не задан, берётся
 *   из config.frontend.api_base_url (относительный '/api' если пуст/не http).
 * @param {function(): string|undefined} [opts.getToken]
 * @param {Object} [opts.configStore] - store конфига; если задан, базовый URL
 *   берётся из config.frontend.api_base_url.
 */
import { debug } from '../debug.js';
import { ApiClient } from '../api/client.js';

export function useApiClient(opts = {}) {
  debug('useApiClient', 'opts.baseUrl=', opts.baseUrl, 'hasToken=', Boolean(opts.getToken), 'hasConfig=', !!opts.configStore);
  const baseUrl = opts.baseUrl ?? (opts.configStore?.getApiBaseUrl?.() ?? '/api');
  return new ApiClient({ baseUrl, getToken: opts.getToken });
}
