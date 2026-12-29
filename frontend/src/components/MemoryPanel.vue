/**
 * Component: MemoryPanel.
 *
 * Панель памяти: поиск, фильтр категории, список записей, кнопка "Запомнить".
 * Использует useMemoryStore().
 */
<script>
import { ref, computed } from 'vue';
import { debug } from '../debug.js';
import { useMemoryStore } from '../stores/memory.js';

export default {
  name: 'MemoryPanel',
  setup() {
    const store = useMemoryStore();
    const visible = ref(false);
    const editText = ref('');
    const editId = ref(null);

    debug('MemoryPanel', 'created');

    function openSaveDialog(record) {
      editId.value = record ? record.id : null;
      editText.value = record ? (record.text || '') : '';
      visible.value = true;
    }

    function closeSaveDialog() {
      visible.value = false;
      editText.value = '';
      editId.value = null;
    }

    async function doSave() {
      if (!editId.value || !editText.value.trim()) {
        debug('MemoryPanel', 'doSave: nothing to save');
        closeSaveDialog();
        return;
      }
      const record = {
        id: editId.value,
        text: editText.value.trim(),
        category: store.categoryFilter.value || '',
        status: 'saved',
        priority: 1,
        source: 'panel',
        project: '',
        branch: '',
        created_at: new Date().toISOString(),
        updated_at: new Date().toISOString(),
        tags: [],
        references: [],
      };
      store.appendRecord(record);
      debug('MemoryPanel', 'saved record', record);
      closeSaveDialog();
    }

    function clearAll() {
      store.clear();
      debug('MemoryPanel', 'cleared');
    }

    const categories = computed(() => [
      ...new Set(store.records.map(r => r.category).filter(Boolean)),
    ].sort());

    return {
      store,
      visible,
      editText,
      editId,
      categories,
      openSaveDialog,
      closeSaveDialog,
      doSave,
      clearAll,
    };
  },
};
</script>

<template>
  <aside class="memory-panel">
    <div class="memory-panel__header">
      <span class="memory-panel__title">Память</span>
      <button class="icon-btn" @click="visible = true" title="Запомнить">Запомнить</button>
    </div>
    <div class="memory-panel__body">
      <div class="memory-panel__toolbar">
        <input
          type="text"
          v-model="store.query"
          placeholder="Поиск…"
          @keyup.enter="store.search(store.query, store.categoryFilter, store.top_k)"
        />
        <select v-model="store.categoryFilter" @change="store.search(store.query, store.categoryFilter, store.top_k)">
          <option value="">Все категории</option>
          <option v-for="c in categories" :key="c" :value="c">{{ c }}</option>
        </select>
        <button class="btn btn--small" @click="store.search(store.query, store.categoryFilter, store.top_k)">Поиск</button>
        <button class="btn btn--small btn--ghost" @click="clearAll">Очистить</button>
      </div>
      <div class="memory-panel__list">
        <div v-for="r in store.records" :key="r.id" class="memory-record">
          <div class="memory-record__head">
            <span class="memory-record__id">#{{ r.id }}</span>
            <span class="memory-record__cat">{{ r.category || '—' }}</span>
            <span class="memory-record__status">{{ r.status || '—' }}</span>
          </div>
          <div class="memory-record__text">{{ r.text || '(пусто)' }}</div>
          <div class="memory-record__meta">
            <span>приоритет: {{ r.priority ?? '—' }}</span>
            <span>источник: {{ r.source || '—' }}</span>
            <span>created: {{ r.created_at ? new Date(r.created_at).toLocaleString() : '—' }}</span>
          </div>
          <button class="icon-btn memory-record__save" @click="openSaveDialog(r)" title="Запомнить">Запомнить</button>
        </div>
        <div v-if="store.records.length === 0" class="memory-panel__empty">Нет записей</div>
      </div>

      <div v-if="visible" class="modal" @click.self="closeSaveDialog">
        <div class="modal__dialog">
          <h3 class="modal__title">Запомнить запись</h3>
          <textarea
            v-model="editText"
            placeholder="Введите текст для сохранения…"
            rows="6"
            @keyup.enter="doSave"
          />
          <div class="modal__actions">
            <button class="btn btn--primary" @click="doSave">Сохранить</button>
            <button class="btn btn--ghost" @click="closeSaveDialog">Отмена</button>
          </div>
        </div>
      </div>
    </div>
  </aside>
</template>

<style scoped>
.memory-panel {
  width: 320px;
  border: 1px solid #ddd;
  border-radius: 8px;
  overflow: hidden;
  background: #fff;
}
.memory-panel__header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  padding: 8px 12px;
  background: #f5f5f5;
  font-weight: 600;
}
.memory-panel__title { font-size: 14px; }
.memory-panel__body { padding: 12px; }
.memory-panel__toolbar {
  display: flex;
  gap: 8px;
  margin-bottom: 10px;
}
.memory-panel__toolbar input, .memory-panel__toolbar select {
  flex: 1;
  padding: 6px 8px;
  border: 1px solid #ccc;
  border-radius: 4px;
}
.memory-panel__list { max-height: 360px; overflow-y: auto; }
.memory-record {
  border: 1px solid #eee;
  border-radius: 6px;
  padding: 8px 10px;
  margin-bottom: 8px;
  background: #fafafa;
}
.memory-record__head {
  display: flex;
  gap: 8px;
  font-size: 12px;
  color: #666;
  margin-bottom: 4px;
}
.memory-record__id { font-weight: 600; color: #333; }
.memory-record__cat { color: #4a90d9; }
.memory-record__status { color: #27ae60; }
.memory-record__text {
  font-size: 13px;
  margin-bottom: 4px;
  white-space: pre-wrap;
  word-break: break-word;
}
.memory-record__meta {
  font-size: 11px;
  color: #888;
  display: flex;
  gap: 8px;
}
.memory-record__save {
  position: static;
  margin-left: auto;
}
.modal {
  position: fixed;
  inset: 0;
  background: rgba(0,0,0,0.4);
  display: flex;
  align-items: center;
  justify-content: center;
  z-index: 100;
}
.modal__dialog {
  background: #fff;
  padding: 20px;
  border-radius: 8px;
  width: 360px;
  max-width: 90vw;
}
.modal__title { margin: 0 0 12px; font-size: 16px; }
.modal__actions { display: flex; gap: 8px; justify-content: flex-end; margin-top: 12px; }
.btn { padding: 6px 12px; border-radius: 4px; border: 1px solid transparent; cursor: pointer; }
.btn--primary { background: #4a90d9; color: #fff; }
.btn--ghost { background: transparent; color: #333; }
.btn--small { padding: 4px 8px; font-size: 12px; }
.icon-btn { background: none; border: none; cursor: pointer; padding: 4px; }
</style>
