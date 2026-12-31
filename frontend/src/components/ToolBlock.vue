<script setup>
/**
 * ToolBlock — шаг инструмента в ходе ассистента: имя, аргументы, результат.
 * Если part.approval — агент ждёт решения человека (HITL), показываем кнопки.
 */
import { computed, ref, watch } from 'vue';
import Icon from './Icon.vue';
import { prettyJson, summarizeToolArgs, formatBytes } from '../utils/format.js';

const props = defineProps({
  part: { type: Object, required: true },
  live: { type: Boolean, default: false },
});
const emit = defineEmits(['decide']);

const open = ref(Boolean(props.part.approval) || Boolean(props.part.isError));
watch(() => props.part.approval, (v) => { if (v) open.value = true; });
watch(() => props.part.isError, (v) => { if (v) open.value = true; });

const running = computed(() => props.part.status === 'running' && !props.part.approval);
const summary = computed(() => summarizeToolArgs(props.part.arguments, 90));
const argsPretty = computed(() => prettyJson(props.part.arguments));
const resultPretty = computed(() => prettyJson(props.part.result, 6000));
const resultSize = computed(() => formatBytes((props.part.result || '').length));

function decide(decision) {
  emit('decide', props.part.callId, decision);
}
</script>

<template>
  <details class="tool" :class="{ 'tool--error': part.isError, 'tool--approval': part.approval, 'tool--open': open }" :open="open">
    <summary class="tool__summary" @click.prevent="open = !open">
      <span class="tool__status">
        <span v-if="running" class="spinner spinner--xs"></span>
        <Icon v-else-if="part.approval" name="shield" :size="14" />
        <Icon v-else-if="part.isError" name="alert" :size="14" />
        <Icon v-else name="check" :size="14" />
      </span>
      <span class="tool__name">{{ part.name || 'инструмент' }}</span>
      <span v-if="summary" class="tool__args">{{ summary }}</span>
      <span class="tool__spacer"></span>
      <span v-if="part.isError" class="tool__tag tool__tag--error">ошибка</span>
      <span v-else-if="part.approval" class="tool__tag tool__tag--warn">нужно разрешение</span>
      <span v-else-if="!running && part.result" class="tool__tag">{{ resultSize }}</span>
      <Icon name="chevron" :size="14" class="tool__chevron" :class="{ 'tool__chevron--open': open }" />
    </summary>

    <div v-if="open" class="tool__body">
      <div v-if="part.approval" class="approval">
        <div class="approval__text">
          Агент хочет выполнить <b>{{ part.name }}</b>. Разрешить выполнение этой команды?
        </div>
        <div class="approval__actions">
          <button class="btn btn--primary btn--xs" type="button" @click="decide('allow')">Разрешить</button>
          <button class="btn btn--ghost btn--xs" type="button" title="Разрешить все дальнейшие инструменты в этом чате" @click="decide('allow_session')">
            На весь чат
          </button>
          <button class="btn btn--danger-ghost btn--xs" type="button" @click="decide('deny')">Отклонить</button>
        </div>
      </div>

      <div v-if="argsPretty" class="tool__section">
        <div class="tool__label">Аргументы</div>
        <pre class="tool__code">{{ argsPretty }}</pre>
      </div>
      <div v-if="part.result" class="tool__section">
        <div class="tool__label">Результат</div>
        <pre class="tool__code" :class="{ 'tool__code--error': part.isError }">{{ resultPretty }}</pre>
      </div>
    </div>
  </details>
</template>
