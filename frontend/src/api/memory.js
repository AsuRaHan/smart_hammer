/**
 * API слой для памяти (Memory).
 *
 * Эндпоинты:
 *   GET    /api/memory?page=&pageSize=  -> { records: [...], total: N }
 *   POST   /api/memory/search           -> { records: [...], total: N }
 *
 * Записи имеют поля: id, text, category, status, priority, source,
 * project, branch, created_at, updated_at, tags, references.
 */
import { debug } from '../debug.js';
import { useApiClient } from '../composables/useApiClient.js';

/**
 * Получить пагинированный список записей памяти.
 * @param {number} [page=1]
 * @param {number} [pageSize=20]
 * @param {object} [opts] - опциональные query-параметры
 * @returns {Promise<{records: object[], total: number}>}
 */
export async function getMemoryRecords(page = 1, pageSize = 20, opts = {}) {
  debug('api.memory.getMemoryRecords', 'page=', page, 'pageSize=', pageSize, 'opts=', opts);
  const api = useApiClient();
  const params = new URLSearchParams();
  params.set('page', page);
  params.set('pageSize', pageSize);
  if (opts.category) params.set('category', opts.category);
  if (opts.status) params.set('status', opts.status);
  const qs = params.toString();
  const res = await api.get('/api/memory?' + qs);
  debug('api.memory.getMemoryRecords', 'raw=', res);
  return res;
}

/**
 * Поиск записей памяти.
 * @param {string} query
 * @param {string} [category]
 * @param {number} [top_k]
 * @returns {Promise<{records: object[], total: number}>}
 */
export async function searchMemory(query, category, top_k) {
  debug('api.memory.searchMemory', 'query=', query, 'category=', category, 'top_k=', top_k);
  const api = useApiClient();
  const body = { query };
  if (category) body.category = category;
  if (top_k) body.top_k = top_k;
  const res = await api.post('/api/memory/search', body);
  debug('api.memory.searchMemory', 'raw=', res);
  return res;
}
