/**
 * Store: memory.
 *
 * Управление записями памяти: загрузка, поиск, фильтрация, добавление
 * через WebSocket (tool_call / tool_result / usage).
 *
 * Эндпоинты:
 *   GET    /api/memory?page=&pageSize=  -> { records: [...], total: N }
 *   POST   /api/memory/search           -> { records: [...], total: N }
 */
import { debug } from '../debug.js';
import { defineStore } from 'pinia';
import { ref } from 'vue';
import { useApiClient } from '../composables/useApiClient.js';
import { getMemoryRecords, searchMemory } from '../api/memory.js';

export const useMemoryStore = defineStore('memory', () => {
  const records = ref([]);
  const loading = ref(false);
  const error = ref(null);

  // Параметры поиска/фильтрации
  const query = ref('');
  const categoryFilter = ref('');
  const top_k = ref(10);

  // --- API ---
  async function loadRecords(page = 1, pageSize = 20) {
    debug('MemoryStore.loadRecords', 'page=', page, 'pageSize=', pageSize);
    loading.value = true;
    error.value = null;
    try {
      const data = await getMemoryRecords(page, pageSize, { category: categoryFilter.value });
      records.value = data?.records ?? [];
      return data;
    } catch (e) {
      debug('MemoryStore.loadRecords', 'error', e);
      error.value = e;
      throw e;
    } finally {
      loading.value = false;
    }
  }

  async function search(q, category, topK) {
    debug('MemoryStore.search', 'q=', q, 'category=', category, 'topK=', topK);
    loading.value = true;
    error.value = null;
    try {
      const data = await searchMemory(q, category, topK);
      records.value = data?.records ?? [];
      return data;
    } catch (e) {
      debug('MemoryStore.search', 'error', e);
      error.value = e;
      throw e;
    } finally {
      loading.value = false;
    }
  }

  // --- Фильтры ---
  function setQuery(q) {
    debug('MemoryStore.setQuery', 'q=', q);
    query.value = q;
  }

  function setCategory(c) {
    debug('MemoryStore.setCategory', 'c=', c);
    categoryFilter.value = c;
  }

  // --- WS-добавление ---
  function appendRecord(record) {
    debug('MemoryStore.appendRecord', record);
    if (!record) return;
    const idx = records.value.findIndex(r => r.id === record.id);
    if (idx >= 0) {
      records.value[idx] = record;
    } else {
      records.value.push(record);
    }
  }

  function clear() {
    debug('MemoryStore.clear');
    records.value = [];
  }

  return {
    records, loading, error,
    query, categoryFilter, top_k,
    loadRecords, search, setQuery, setCategory, appendRecord, clear,
  };
});
