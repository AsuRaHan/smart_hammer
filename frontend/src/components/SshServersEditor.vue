<script setup>
/**
 * SshServersEditor — справочник SSH-серверов (ssh.servers: { id: {host, port, user, ...} }).
 * Карточка на сервер: id (ключ), поля из SSH_SERVER_FIELDS, удаление.
 */
import { computed, nextTick, ref, watch } from 'vue';
import Icon from './Icon.vue';
import { SSH_SERVER_FIELDS, EMPTY_SSH_SERVER } from '../utils/settingsSchema.js';

const props = defineProps({
  modelValue: { type: Object, default: () => ({}) },
});
const emit = defineEmits(['update:modelValue']);

/** Локальная копия: [{ key, data }] — ключ редактируется отдельно от данных. */
const rows = ref(toRows(props.modelValue));
const listEl = ref(null);
const keyErrors = ref({});

function toRows(obj) {
  return Object.entries(obj && typeof obj === 'object' ? obj : {}).map(([key, data]) => ({
    key,
    data: { ...EMPTY_SSH_SERVER, ...(data && typeof data === 'object' ? data : {}) },
  }));
}

function emitRows() {
  const out = {};
  for (const r of rows.value) {
    if (!r.key) continue;
    out[r.key] = { ...r.data };
  }
  emit('update:modelValue', out);
}

// Внешняя синхронизация (загрузка / отмена правок) — только если содержимое реально другое.
watch(() => props.modelValue, (v) => {
  const same = JSON.stringify(v ?? {}) === JSON.stringify(rowsToObject(rows.value));
  if (!same) {
    rows.value = toRows(v);
    keyErrors.value = {};
  }
});

function rowsToObject(list) {
  const out = {};
  for (const r of list) if (r.key) out[r.key] = { ...r.data };
  return out;
}

const entries = computed(() => rows.value);

function setField(row, fieldKey, value) {
  row.data[fieldKey] = fieldKey === 'port' ? (value === '' || Number.isNaN(Number(value)) ? 22 : Number(value)) : value;
  emitRows();
}

function renameKey(row, newKey) {
  const key = newKey.trim();
  keyErrors.value[row.key] = '';
  if (!key) { keyErrors.value[row.key] = 'Ключ не может быть пустым'; return; }
  if (key.includes('.')) { keyErrors.value[row.key] = 'Без точек в ключе'; return; }
  if (rows.value.some((r) => r !== row && r.key === key)) { keyErrors.value[row.key] = 'Такой ключ уже есть'; return; }
  row.key = key;
  emitRows();
}

async function add() {
  let n = rows.value.length + 1;
  let key = `server-${n}`;
  while (rows.value.some((r) => r.key === key)) key = `server-${++n}`;
  rows.value.push({ key, data: { ...EMPTY_SSH_SERVER } });
  emitRows();
  await nextTick();
  const inputs = listEl.value?.querySelectorAll('.ssh-card__id input');
  inputs?.[inputs.length - 1]?.focus();
}

function remove(row) {
  rows.value = rows.value.filter((r) => r !== row);
  emitRows();
}
</script>

<template>
  <div ref="listEl" class="ssh-list">
    <div v-for="row in entries" :key="row.key + row.data.host" class="ssh-card">
      <div class="ssh-card__head">
        <label class="ssh-card__id">
          <span class="ssh-card__id-label">ID</span>
          <input class="input input--sm" type="text" :value="row.key" spellcheck="false"
                 :class="{ 'input--error': keyErrors[row.key] }"
                 @change="renameKey(row, $event.target.value)" />
        </label>
        <span v-if="keyErrors[row.key]" class="ssh-card__error">{{ keyErrors[row.key] }}</span>
        <button class="ssh-card__remove" type="button" title="Удалить сервер" @click="remove(row)">
          <Icon name="trash" :size="14" />
        </button>
      </div>
      <div class="ssh-card__grid">
        <label v-for="f in SSH_SERVER_FIELDS" :key="f.key" class="ssh-card__field">
          <span class="ssh-card__field-label">{{ f.label }}</span>
          <input
            class="input input--sm"
            :type="f.type"
            :value="row.data[f.key] ?? ''"
            :placeholder="f.placeholder"
            :min="f.min" :max="f.max" :step="f.step"
            spellcheck="false"
            autocomplete="new-password"
            @input="setField(row, f.key, $event.target.value)"
          />
        </label>
      </div>
    </div>
    <div v-if="!entries.length" class="ssh-list__empty">Серверы не настроены</div>
    <button class="btn btn--ghost btn--xs" type="button" @click="add">
      <Icon name="plus" :size="14" /> Добавить сервер
    </button>
  </div>
</template>
