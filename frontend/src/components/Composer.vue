<script>
/**
 * Component: Composer.
 *
 * Сборник: MessageInput (форма), блок прикреплений изображений, кнопки stop/clear.
 * API сохранён для обратной совместимости с App.vue.
 */
import { ref, computed } from 'vue';
import MessageInput from './MessageInput.vue';

export default {
  name: 'Composer',
  components: { MessageInput },
  props: {
    disabled: { type: Boolean, default: false },
  },
  emits: ['send', 'stop', 'clicked'],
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

    function clicked(payload) {
      emit('clicked', payload);
    }

    function clear() {
      text.value = '';
      images.value = [];
    }

    function removeImage(i) {
      images.value.splice(i, 1);
    }

    return { text, images, sending, hasContent, submit, stop, clicked, clear, removeImage };
  },
};
</script>

<template>
  <footer class="composer">
    <div class="message-input">
      <MessageInput
        :disabled="disabled || sending"
        @send="submit"
        @stop="stop"
      />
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
