<script setup>
/**
 * MessageTurn — один ход диалога: сообщение пользователя, ответ ассистента
 * (из частей: размышления / текст / инструменты), ошибка или служебная строка.
 */
import { computed, ref } from 'vue';
import ReasoningBlock from './ReasoningBlock.vue';
import ToolBlock from './ToolBlock.vue';
import Icon from './Icon.vue';
import { formatTime } from '../utils/format.js';
import { renderMarkdown } from '../utils/markdown.js';
import { hasVisibleParts } from '../utils/chatStream.js';

const props = defineProps({
  turn: { type: Object, required: true },
});
const emit = defineEmits(['decide']);

const copied = ref(false);

const isUser = computed(() => props.turn.role === 'user');
const isError = computed(() => props.turn.role === 'error');
const isSystem = computed(() => props.turn.role === 'system');
const isAssistant = computed(() => props.turn.role === 'assistant');
const streamingHere = computed(() => Boolean(props.turn.streaming));

const time = computed(() => formatTime(props.turn.ts));
const showTyping = computed(() => isAssistant.value && streamingHere.value && !hasVisibleParts(props.turn));
const showAborted = computed(() => isAssistant.value && props.turn.aborted && !hasVisibleParts(props.turn));

const contentText = computed(() =>
  (props.turn.parts || []).filter((p) => p.type === 'content').map((p) => p.text).join('\n\n'),
);

/** Копирует текст ответа (без размышлений и инструментов). */
async function copyContent() {
  try {
    await navigator.clipboard.writeText(contentText.value);
    copied.value = true;
    setTimeout(() => { copied.value = false; }, 1500);
  } catch (_) { /* буфер недоступен — игнорируем */ }
}

function onDecide(callId, decision) {
  emit('decide', { callId, decision });
}
</script>

<template>
  <!-- Служебная строка -->
  <div v-if="isSystem" class="sysnote">
    <Icon name="info" :size="14" />
    <span>{{ turn.text }}</span>
  </div>

  <!-- Сообщение пользователя -->
  <article v-else-if="isUser" class="msg msg--user">
    <div class="msg__bubble">
      <div v-if="turn.text" class="msg__text">{{ turn.text }}</div>
      <div v-if="turn.images?.length" class="msg__images" :class="{ 'msg__images--many': turn.images.length > 1 }">
        <a v-for="(src, i) in turn.images" :key="i" class="msg__image" :href="src" target="_blank" rel="noopener">
          <img :src="src" alt="Вложение" loading="lazy" />
        </a>
      </div>
    </div>
    <div class="msg__meta msg__meta--user">{{ time }}</div>
  </article>

  <!-- Ошибка -->
  <article v-else-if="isError" class="msg msg--assistant msg--error">
    <div class="msg__avatar msg__avatar--error"><Icon name="alert" :size="14" /></div>
    <div class="msg__body">
      <div class="msg__error-text">{{ turn.text }}</div>
    </div>
  </article>

  <!-- Ответ ассистента -->
  <article v-else class="msg msg--assistant" :class="{ 'msg--streaming': streamingHere }">
    <div class="msg__avatar">S</div>
    <div class="msg__body">
      <template v-for="(part, i) in turn.parts || []" :key="i">
        <ReasoningBlock v-if="part.type === 'reasoning'" :text="part.text" :live="streamingHere" />
        <ToolBlock v-else-if="part.type === 'tool'" :part="part" :live="streamingHere" @decide="onDecide" />
        <div v-else-if="part.type === 'content' && part.text" class="markdown msg__content" v-html="renderMarkdown(part.text)" />
      </template>

      <div v-if="showTyping" class="typing" aria-label="Агент думает">
        <span></span><span></span><span></span>
      </div>
      <div v-else-if="showAborted" class="msg__aborted">Генерация прервана — соединение с сервером потеряно.</div>

      <div v-if="!streamingHere && contentText" class="msg__actions">
        <button class="msg__action" type="button" :title="copied ? 'Скопировано' : 'Копировать ответ'" @click="copyContent">
          <Icon :name="copied ? 'check' : 'copy'" :size="14" />
          <span>{{ copied ? 'Скопировано' : 'Копировать' }}</span>
        </button>
        <span class="msg__time">{{ time }}</span>
      </div>
    </div>
  </article>
</template>
