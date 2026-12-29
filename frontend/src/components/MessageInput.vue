<script>
/**
 * Component: MessageInput.
 *
 * Форма ввода текста сообщения с кнопкой отправки.
 * Выделенный подкомпонент Composer.
 */
import { ref, computed, watch } from 'vue';

export default {
  name: 'MessageInput',
  props: {
    modelValue: { type: String, default: '' },
    disabled: { type: Boolean, default: false },
    images: { type: Array, default: () => [] },
    addImage: { type: Function, default: null },
    removeImage: { type: Function, default: null },
  },
  emits: ['update:modelValue', 'send', 'stop', 'clicked'],
  setup(props, { emit }) {
    const text = ref(props.modelValue);

    // Синхронизация modelValue (v-model)
    watch(() => props.modelValue, (v) => { text.value = v ?? ''; });
    function onInput(e) { text.value = e.target.value; emit('update:modelValue', text.value); }

    const hasContent = computed(() => text.value.trim().length > 0 || (props.images?.length > 0));

    function submit() {
      if (!hasContent.value || props.disabled) return;
      emit('send', { text: text.value, images: props.images ?? [] });
    }

    function stop() { emit('stop'); }

    function clear() {
      text.value = '';
      emit('update:modelValue', '');
    }

    function handleSendClick() {
      console.log('[MessageInput] send clicked:', { text: text.value, images: props.images ?? [] });
      emit('clicked', { text: text.value, images: props.images ?? [] });
      submit();
    }

    function handleKeydown(e) {
      if (e.key === 'Enter' && !e.shiftKey) {
        e.preventDefault();
        submit();
      }
      // Shift+Enter — перенос, ничего не делаем
    }

    return { text, hasContent, submit, stop, handleSendClick, handleKeydown };
  },
};
</script>

<template>
  <div class="message-input">
    <div class="message-input__wrapper">
      <textarea
        v-model="text"
        rows="4"
        placeholder="Текст или фото… (Enter — отправить, Shift+Enter — перенос)"
        :disabled="disabled"
        @keydown="handleKeydown"
      ></textarea>
      <button
        class="send-btn"
        @click="handleSendClick"
        :disabled="!hasContent || disabled"
        title="Отправить"
      >
        <svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
          <path d="M22 2 11 13"/>
          <path d="M22 2 15 22l-4-9-9-4 20-7z"/>
        </svg>
      </button>
      <button
        class="icon-btn"
        @click="stop"
        :disabled="disabled"
        title="Стоп"
      >Стоп</button>
      <button
        class="icon-btn"
        @click="clear"
        :disabled="disabled"
        title="Очистить"
      >Очистить</button>
    </div>
  </div>
</template>
