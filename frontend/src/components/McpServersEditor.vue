<script setup>
/**
 * McpServersEditor — список MCP-серверов (mcp.servers: [{ id, url }]).
 */
import { nextTick, ref, watch } from 'vue';
import Icon from './Icon.vue';

const props = defineProps({
  modelValue: { type: Array, default: () => [] },
});
const emit = defineEmits(['update:modelValue']);

const rows = ref(toRows(props.modelValue));
const listEl = ref(null);

function toRows(list) {
  return (Array.isArray(list) ? list : []).map((item) => ({
    id: String(item?.id ?? ''),
    url: String(item?.url ?? ''),
  }));
}

function emitRows() {
  emit('update:modelValue', rows.value.map((r) => ({ id: r.id.trim(), url: r.url.trim() })));
}

watch(() => props.modelValue, (v) => {
  const incoming = toRows(v);
  const same = JSON.stringify(incoming) === JSON.stringify(rows.value.map((r) => ({ id: r.id.trim(), url: r.url.trim() })));
  if (!same) rows.value = incoming;
});

function update(row, key, value) {
  row[key] = value;
  emitRows();
}

async function add() {
  rows.value.push({ id: '', url: '' });
  emitRows();
  await nextTick();
  const inputs = listEl.value?.querySelectorAll('.mcp-row input');
  inputs?.[inputs.length - 2]?.focus();
}

function remove(row) {
  rows.value = rows.value.filter((r) => r !== row);
  emitRows();
}
</script>

<template>
  <div ref="listEl" class="mcp-list">
    <div v-for="(row, i) in rows" :key="i" class="mcp-row">
      <input class="input input--sm mcp-row__id" type="text" placeholder="id (например VisualStudio)" spellcheck="false"
             :value="row.id" @input="update(row, 'id', $event.target.value)" />
      <input class="input input--sm mcp-row__url" type="text" placeholder="http://localhost:5050/sse" spellcheck="false"
             :value="row.url" @input="update(row, 'url', $event.target.value)" />
      <button class="mcp-row__remove" type="button" title="Удалить" @click="remove(row)">
        <Icon name="x" :size="14" />
      </button>
    </div>
    <div v-if="!rows.length" class="mcp-list__empty">MCP-серверы не настроены</div>
    <button class="btn btn--ghost btn--xs" type="button" @click="add">
      <Icon name="plus" :size="14" /> Добавить сервер
    </button>
  </div>
</template>
