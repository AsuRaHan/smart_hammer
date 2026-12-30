<script setup>
/**
 * ConfigField — одно поле формы настроек по схеме (utils/settingsSchema.js).
 * Значение читается/пишется по dot-пути родителем (SettingsView).
 */
import { computed, ref } from 'vue';
import Icon from './Icon.vue';
import StringListEditor from './StringListEditor.vue';
import SshServersEditor from './SshServersEditor.vue';
import McpServersEditor from './McpServersEditor.vue';

const props = defineProps({
  field: { type: Object, required: true },
  modelValue: { type: [String, Number, Boolean, Array, Object], default: undefined },
});
const emit = defineEmits(['update:modelValue']);

const showSecret = ref(false);
const id = computed(() => 'fld-' + props.field.path.replace(/\./g, '-'));

function set(v) { emit('update:modelValue', v); }

function onNumber(e) {
  const raw = e.target.value;
  if (raw === '' || raw === '-' || Number.isNaN(Number(raw))) return;   // незавершённый ввод не отправляем
  set(Number(raw));
}

function syncNumber(e) {
  // При потере фокуса возвращаем в поле сохранённое значение, если ввод пуст.
  if (e.target.value === '' || Number.isNaN(Number(e.target.value))) e.target.value = props.modelValue ?? '';
}
</script>

<template>
  <div class="field" :class="`field--${field.type}`">
    <label class="field__label" :for="id">
      <span class="field__name">{{ field.label }}</span>
      <span class="field__key">{{ field.path }}</span>
      <span v-if="field.hint" class="field__hint">{{ field.hint }}</span>
    </label>

    <div class="field__control">
      <span v-if="field.type === 'readonly'" class="field__readonly">{{ modelValue ?? '—' }}</span>

      <label v-else-if="field.type === 'checkbox'" class="switch">
        <input :id="id" type="checkbox" :checked="Boolean(modelValue)" @change="set($event.target.checked)" />
        <span class="switch__track"></span>
      </label>

      <select v-else-if="field.type === 'select'" :id="id" class="input" :value="modelValue" @change="set($event.target.value)">
        <option v-for="opt in field.options" :key="opt" :value="opt">{{ opt }}</option>
      </select>

      <textarea
        v-else-if="field.type === 'textarea'"
        :id="id"
        class="input input--area"
        :value="modelValue ?? ''"
        :rows="field.rows || 6"
        spellcheck="false"
        @input="set($event.target.value)"
      ></textarea>

      <div v-else-if="field.type === 'password'" class="input-wrap">
        <input
          :id="id"
          class="input"
          :type="showSecret ? 'text' : 'password'"
          :value="modelValue ?? ''"
          autocomplete="new-password"
          spellcheck="false"
          @input="set($event.target.value)"
        />
        <button class="input-wrap__eye" type="button" :title="showSecret ? 'Скрыть' : 'Показать'" @click="showSecret = !showSecret">
          <Icon :name="showSecret ? 'eyeOff' : 'eye'" :size="15" />
        </button>
      </div>

      <input
        v-else-if="field.type === 'number'"
        :id="id"
        class="input input--num"
        type="number"
        :value="modelValue ?? ''"
        :min="field.min"
        :max="field.max"
        :step="field.step ?? 1"
        @input="onNumber"
        @blur="syncNumber"
      />

      <StringListEditor v-else-if="field.type === 'stringList'" :model-value="Array.isArray(modelValue) ? modelValue : []" @update:model-value="set" />
      <SshServersEditor v-else-if="field.type === 'sshServers'" :model-value="modelValue || {}" @update:model-value="set" />
      <McpServersEditor v-else-if="field.type === 'mcpServers'" :model-value="Array.isArray(modelValue) ? modelValue : []" @update:model-value="set" />

      <input
        v-else
        :id="id"
        class="input"
        type="text"
        :value="modelValue ?? ''"
        :placeholder="field.placeholder"
        spellcheck="false"
        @input="set($event.target.value)"
      />
    </div>
  </div>
</template>
