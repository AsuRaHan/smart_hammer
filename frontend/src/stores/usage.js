/**
 * Store: usage.
 *
 * Метрики окна модели (context usage) из GET /api/usage и WS-события 'usage'.
 */
import { debug } from '../debug.js';
import { defineStore } from 'pinia';
import { ref } from 'vue';
import { useApiClient } from '../composables/useApiClient.js';

export const useUsageStore = defineStore('usage', () => {
  const usage = ref(null);
  const loading = ref(false);
  const error = ref(null);

  debug('UsageStore', 'created');

  async function load() {
    debug('UsageStore.load');
    loading.value = true;
    error.value = null;
    try {
      const api = useApiClient();
      const data = await api.get('/api/usage');
      debug('UsageStore.load', 'raw=', data);
      usage.value = data;
    } catch (e) {
      debug('UsageStore.load', 'error', e);
      error.value = e;
      throw e;
    } finally {
      loading.value = false;
    }
    return data;
  }

  function appendUsage(payload) {
    debug('UsageStore.appendUsage', payload);
    if (!payload) return;
    usage.value = payload;
  }

  return { usage, loading, error, load, appendUsage };
});
