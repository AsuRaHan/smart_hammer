/**
 * API-слой: usage.
 *
 * Эндпоинт: GET /api/usage
 * Ответ: { n_ctx, used, pct, ok, model, ts }
 */
import { useApiClient } from '../composables/useApiClient.js';

/**
 * Получить текущие метрики использования окна модели.
 * @returns {Promise<{n_ctx:number,used:number,pct:number,ok:boolean,model:string,ts:string}>}
 */
export function getUsage() {
  const api = useApiClient();
  return api.get('/api/usage');
}