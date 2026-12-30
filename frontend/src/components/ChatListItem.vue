<script setup>
/**
 * ChatListItem — строка чата в списке: заголовок, время, число сообщений,
 * индикатор генерации, перенос в папку и удаление (с подтверждением на месте).
 */
import { ref } from 'vue';
import Icon from './Icon.vue';
import MoveChatMenu from './MoveChatMenu.vue';

defineProps({
  chat: { type: Object, required: true },
  active: { type: Boolean, default: false },
  when: { type: String, default: '' },
  streaming: { type: Boolean, default: false },
});
const emit = defineEmits(['select', 'delete']);

const confirming = ref(false);
let confirmTimer = null;

function onDelete(e) {
  e.stopPropagation();
  if (confirming.value) {
    emit('delete');
    confirming.value = false;
    return;
  }
  confirming.value = true;
  clearTimeout(confirmTimer);
  confirmTimer = setTimeout(() => { confirming.value = false; }, 3000);
}
</script>

<template>
  <div
    class="chat-item"
    :class="{ 'chat-item--active': active }"
    role="button"
    tabindex="0"
    :title="chat.title"
    @click="emit('select')"
    @keydown.enter.prevent="emit('select')"
  >
    <span class="chat-item__dot" :class="{ 'chat-item__dot--live': streaming }"></span>
    <span class="chat-item__body">
      <span class="chat-item__title">{{ chat.title || 'Без названия' }}</span>
      <span class="chat-item__meta">
        <span>{{ when }}</span>
        <span v-if="chat.message_count" class="chat-item__count">{{ chat.message_count }}</span>
        <span v-if="streaming" class="chat-item__live">пишет…</span>
      </span>
    </span>
    <span class="chat-item__actions">
      <MoveChatMenu :chat="chat" />
      <button
        class="chat-item__delete"
        type="button"
        :class="{ 'chat-item__delete--confirm': confirming }"
        :title="confirming ? 'Нажмите ещё раз для удаления' : 'Удалить чат'"
        :aria-label="confirming ? 'Подтвердить удаление' : 'Удалить чат'"
        @click="onDelete"
      >
        <Icon :name="confirming ? 'check' : 'trash'" :size="15" />
      </button>
    </span>
  </div>
</template>
