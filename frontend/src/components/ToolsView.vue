<script setup>
/**
 * ToolsView — менеджер инструментов: переключатели включения (POST /api/tools/enable|disable),
 * поиск, группировка по типу (локальные / MCP), массовые действия.
 */
import { computed, onMounted, ref } from 'vue';
import { useToolsStore } from '../stores/tools.js';
import Icon from './Icon.vue';

const store = useToolsStore();
const search = ref('');

onMounted(() => {
  if (!store.tools.length) store.load();
});

const filtered = computed(() => {
  const q = search.value.trim().toLowerCase();
  if (!q) return store.tools;
  return store.tools.filter((t) => t.name.toLowerCase().includes(q) || t.description.toLowerCase().includes(q));
});

const groups = computed(() => [
  { kind: 'local', title: 'Локальные инструменты', items: filtered.value.filter((t) => t.kind === 'local') },
  { kind: 'mcp', title: 'MCP-инструменты', items: filtered.value.filter((t) => t.kind === 'mcp') },
].filter((g) => g.items.length));

const enabledOf = (items) => items.filter((t) => t.enabled).length;

async function onToggle(tool, enabled) {
  const ok = await store.setEnabled(tool.name, enabled);
  if (!ok) await store.load();   // вернуть реальное состояние с сервера
}
</script>

<template>
  <div class="tools">
    <header class="view-head">
      <div class="view-head__text">
        <h1 class="view-head__title">Инструменты</h1>
        <p class="view-head__sub">
          Включённые инструменты агент может вызывать. Переключатели сохраняются в
          <code>config.json → tools.default_enabled</code>; MCP-инструментами управляет MCP-сервер.
        </p>
      </div>
      <div class="view-head__actions">
        <button class="btn btn--ghost btn--sm" type="button" :disabled="store.saving" @click="store.setAllLocal(true)">Включить все локальные</button>
        <button class="btn btn--ghost btn--sm" type="button" :disabled="store.saving" @click="store.setAllLocal(false)">Выключить все локальные</button>
        <button class="icon-btn" type="button" title="Обновить" @click="store.load()">
          <Icon name="refresh" :size="16" />
        </button>
      </div>
    </header>

    <div class="search tools__search">
      <Icon name="search" :size="15" />
      <input v-model="search" type="search" placeholder="Поиск по имени или описанию…" aria-label="Поиск инструментов" />
      <span class="tools__counter">{{ store.enabledCount }} / {{ store.tools.length }} вкл.</span>
    </div>

    <div class="tools__body">
      <div v-if="store.loading && !store.tools.length" class="view-state">
        <span class="spinner"></span> Загрузка инструментов…
      </div>
      <div v-else-if="store.error && !store.tools.length" class="notice notice--error">
        <Icon name="alert" :size="15" />
        <span>Не удалось загрузить инструменты: {{ store.error.message }}</span>
        <button class="btn btn--ghost btn--xs" type="button" @click="store.load()">Повторить</button>
      </div>
      <div v-else-if="!groups.length" class="view-state">Ничего не найдено</div>

      <section v-for="group in groups" :key="group.kind" class="tools__group">
        <h2 class="tools__group-title">
          {{ group.title }}
          <span class="tools__group-count">{{ enabledOf(group.items) }} / {{ group.items.length }}</span>
        </h2>
        <div v-for="tool in group.items" :key="tool.name" class="tool-row" :class="{ 'tool-row--on': tool.enabled }">
          <label class="switch" :title="tool.enabled ? 'Выключить' : 'Включить'">
            <input type="checkbox" :checked="tool.enabled" :disabled="store.saving" @change="onToggle(tool, $event.target.checked)" />
            <span class="switch__track"></span>
          </label>
          <div class="tool-row__text">
            <div class="tool-row__name">
              <span class="tool-row__id">{{ tool.name }}</span>
              <span class="tool-row__kind" :class="`tool-row__kind--${tool.kind}`">{{ tool.kind === 'mcp' ? 'MCP' : 'локальный' }}</span>
            </div>
            <div class="tool-row__desc">{{ tool.description || 'Без описания' }}</div>
          </div>
        </div>
      </section>
    </div>
  </div>
</template>
