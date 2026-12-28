<script>
/**
 * Component: Messages.
 *
 * Визуализация истории чата из store chats.
 * Обновляется через store.activeMessages (похоже на WebSocket-обработку).
 */
import { computed } from 'vue';
import { useChatStore } from '../stores/chats.js';

export default {
  name: 'Messages',
  setup() {
    const store = useChatStore();
    const messages = computed(() => store.activeMessages);

    function formatReasoning(role, text) {
      if (!text) return '';
      const lines = text.split('\n').map(l => l.trim()).filter(Boolean);
      return lines.length ? lines.slice(0, 6).join('\n') : text.slice(0, 120);
    }

    return { messages, formatReasoning };
  },
};
</script>

<template>
  <section class="messages" id="messages">
    <div v-if="messages.length === 0" class="welcome">
      <div class="welcome__logo">S</div>
      <h1>Привет, я Smart Hammer</h1>
      <p>Ваш AI-агент. Задайте вопрос или начните с подсказки.</p>
    </div>
    <div v-else class="messages__list">
      <div v-for="m in messages" :key="m.id" class="msg" :class="m.role">
        <div class="msg__bubble">
          <div class="msg__user" v-if="m.role === 'user'">Вы</div>
          <div class="msg__bot" v-else>Smart Hammer</div>
          <div class="msg__content">{{ m.content }}</div>
          <div v-if="m.images?.length" class="msg__images">
            <img v-for="(img, i) in m.images" :key="i" :src="img" alt="attachment" />
          </div>
          <div v-if="m.reasoning" class="msg__reasoning">{{ formatReasoning(m.role, m.reasoning) }}</div>
        </div>
      </div>
    </div>
  </section>
</template>
