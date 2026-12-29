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
 * @param {string} [opts.baseUrl=''] - базовый путь API. Если не задан, берётся пусто
 *   (эндпоинты уже включают /api, например /api/chats). В проде берётся из
 *   config.frontend.api_base_url.
 * @param {function(): string|undefined} [opts.getToken]
 * @param {Object} [opts.configStore] - store конфига; если задан, базовый URL
 *   берётся из config.frontend.api_base_url.
 */
import { debug } from '../debug.js';
import { ApiClient } from '../api/client.js';

export function useApiClient(opts = {}) {
  debug('useApiClient', 'opts.baseUrl=', opts.baseUrl, 'hasToken=', Boolean(opts.getToken), 'hasConfig=', !!opts.configStore);
  const baseUrl = opts.baseUrl ?? '';
  return new ApiClient({ baseUrl, getToken: opts.getToken });
}
