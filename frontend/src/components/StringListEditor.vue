<script setup>
/**
 * StringListEditor — редактор массива строк (tools.default_enabled, tools.disabled).
 * Пустые строки убираются при потере фокуса.
 */
import { nextTick, ref, watch } from 'vue';
import Icon from './Icon.vue';

const props = defineProps({
  modelValue: { type: Array, default: () => [] },
});
const emit = defineEmits(['update:modelValue']);

const items = ref(props.modelValue.map(String));
const listEl = ref(null);

const cleaned = () => items.value.map((s) => s.trim()).filter(Boolean);

// Внешнее обновление (загрузка/отмена правок) синхронизирует локальный список,
// но не трогает пустую строку, которую пользователь только начал вводить.
watch(() => props.modelValue, (v) => {
  const incoming = Array.isArray(v) ? v : [];
  if (JSON.stringify(incoming) === JSON.stringify(cleaned())) return;
  items.value = incoming.map(String);
});

function update(i, v) {
  items.value[i] = v;
  emit('update:modelValue', [...items.value]);
}

function commit() {
  const cleanedItems = cleaned();
  items.value = cleanedItems;
  emit('update:modelValue', [...cleanedItems]);
}

async function add() {
  commit();
  items.value.push('');
  await nextTick();
  const inputs = listEl.value?.querySelectorAll('input');
  inputs?.[inputs.length - 1]?.focus();
}

function remove(i) {
  items.value.splice(i, 1);
  emit('update:modelValue', [...items.value]);
}
</script>

<template>
  <div ref="listEl" class="strlist">
    <div v-for="(item, i) in items" :key="i" class="strlist__row">
      <input class="input" type="text" :value="item" spellcheck="false" @input="update(i, $event.target.value)" @blur="commit" />
      <button class="strlist__remove" type="button" title="Удалить" @click="remove(i)">
        <Icon name="x" :size="14" />
      </button>
    </div>
    <div v-if="!items.length" class="strlist__empty">Список пуст</div>
    <button class="btn btn--ghost btn--xs strlist__add" type="button" @click="add">
      <Icon name="plus" :size="14" /> Добавить
    </button>
  </div>
</template>
