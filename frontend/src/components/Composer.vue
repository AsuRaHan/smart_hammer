<script>
/**
 * Component: Composer.
 *
 * Поле ввода сообщения, прикрепление картинок, кнопки отправки и стоп.
 */
import { ref, computed } from 'vue';

export default {
  name: 'Composer',
  props: {
    disabled: { type: Boolean, default: false },
  },
  emits: ['send', 'stop'],
  setup(props, { emit }) {
    const text = ref('');
    const images = ref([]);
    const sending = ref(false);

    const hasContent = computed(() => text.value.trim().length > 0 || images.value.length > 0);

    function submit() {
      if (!hasContent.value || sending.value) return;
      sending.value = true;
      try {
        emit('send', { text: text.value, images: images.value });
      } finally {
        sending.value = false;
      }
    }

    function stop() {
      emit('stop');
    }

    function clear() {
      text.value = '';
      images.value = [];
    }

    function removeImage(i) {
      images.value.splice(i, 1);
    }

    return { text, images, sending, hasContent, submit, stop, clear, removeImage };
  },
};
</script>

<template>
  <footer class="composer">
    <div class="composer__box">
      <textarea
        v-model="text"
        rows="4"
        placeholder="Текст или фото… (Enter — отправить, Shift+Enter — перенос)"
        :disabled="disabled || sending"
      ></textarea>
      <button class="send-btn" @click="submit" :disabled="!hasContent || sending" title="Отправить">
        <svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
          <path d="M22 2 11 13"/>
          <path d="M22 2 15 22l-4-9-9-4 20-7z"/>
        </svg>
      </button>
    </div>
    <div class="composer__attachments">
      <div v-if="images.length" class="composer__attachments-list">
        <div v-for="(img, i) in images" :key="i" class="attachment">
          <img :src="img" alt="attachment" />
          <button class="attachment__remove" @click="removeImage(i)" title="Удалить">×</button>
        </div>
      </div>
    </div>
    <div class="composer__hint">SHam может ошибаться. Проверяйте важную информацию.</div>
    <div class="composer__actions">
      <button class="icon-btn" @click="stop" title="Стоп">Стоп</button>
      <button class="icon-btn" @click="clear" title="Очистить">Очистить</button>
    </div>
  </footer>
</template>
