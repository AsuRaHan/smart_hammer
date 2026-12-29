<script>
/**
 * Component: ToolPanel.
 *
 * Панель управления инструментами агента: список, чекбоксы включения,
 * кнопка синхронизации с /api/tools и поиск по названию.
 */
import { ref, computed } from 'vue';
import { useToolsStore } from '../stores/tools.js';
import { useApiClient } from '../composables/useApiClient.js';

export default {
  name: 'ToolPanel',
  setup() {
    const toolsStore = useToolsStore();
    const api = useApiClient({});
    const search = ref('');
    const loading = ref(false);

    const filteredTools = computed(() => {
      const q = search.value.toLowerCase();
      return toolsStore.tools.filter(t => t.name && t.name.toLowerCase().includes(q));
    });

    function toggleTool(name, enabled) {
      toolsStore.toggle(name, enabled);
    }

    async function sync() {
      try {
        const list = await api.get('/tools');
        toolsStore.setTools(list);
      } catch (e) {
        console.error('ToolPanel sync failed', e);
      }
    }

    return { search, filteredTools, toggleTool, sync, loading };
  },
};
</script>

<template>
  <div class="tool-panel">
    <div class="tool-panel__header">
      <h3>Инструменты</h3>
      <button class="tool-panel__btn" @click="sync">Синхронизировать</button>
    </div>
    <input class="tool-panel__search" type="text" v-model="search" placeholder="Поиск…" />
    <ul class="tool-panel__list">
      <li v-for="tool in filteredTools" :key="tool.name" class="tool-panel__item">
        <label class="tool-panel__row">
          <input
            type="checkbox"
            :checked="toolsStore.enabledTools.includes(tool.name)"
            :disabled="loading"
            @change="toggleTool(tool.name, !toolsStore.enabledTools.includes(tool.name))"
          />
          <span class="tool-panel__name">{{ tool.name }}</span>
          <span class="tool-panel__status">{{ toolsStore.enabledTools.includes(tool.name) ? 'включён' : 'выключен' }}</span>
        </label>
      </li>
      <li v-if="filteredTools.length === 0" class="tool-panel__empty">Инструменты не найдены.</li>
    </ul>
  </div>
</template>
