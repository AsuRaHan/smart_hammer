<script>
/**
 * Component: ChatList.
 *
 * Визуализация списка чатов из store chats.
 */
import { computed } from 'vue';
import { debug } from '../debug.js';
import { useChatStore } from '../stores/chats.js';

export default {
  name: 'ChatList',
  props: {
    filter: { type: String, default: '' },
  },
  setup(props) {
    const store = useChatStore();

    const filtered = computed(() => {
      const q = props.filter.trim().toLowerCase();
      if (!q) return store.chats;
      return store.chats.filter(c => c.title.toLowerCase().includes(q));
    });

    function initials(title) {
      const m = (title || '').trim().charAt(0);
      return m ? m.toUpperCase() : '?';
    }

    function formatSub(iso) {
      if (!iso) return '';
      const d = new Date(iso);
      if (isNaN(d)) return '';
      const now = new Date();
      if (d.toDateString() === now.toDateString()) {
        return d.toLocaleTimeString('ru-RU', { hour: '2-digit', minute: '2-digit' });
      }
      return d.toLocaleDateString('ru-RU', { day: '2-digit', month: 'short' });
    }

    return {
      filtered,
      formatSub,
      initials,
      selectChat: store.setActiveChatId,
      createChat: store.createChatInFolder,
      deleteChat: store.deleteChat,
      store,
    };
  },
};
</script>

<template>
  <nav class="chat-list">
    <div class="chat-list__header">
      <span class="chat-list__title">Чаты</span>
      <button class="icon-btn" @click="createChat" title="Новый чат">+</button>
    </div>
    <div class="chat-list__items">
      <div
        v-for="c in filtered"
        :key="c.id"
        class="chat-item"
        :class="{ active: store.activeChatId === c.id }"
        @click="selectChat(c.id)"
      >
        <span class="chat-item__avatar">{{ initials(c.title) }}</span>
        <div class="chat-item__body">
          <div class="chat-item__title">{{ c.title }}</div>
          <div class="chat-item__sub">{{ formatSub(c.updated_at) }}</div>
        </div>
        <button class="icon-btn chat-item__del" @click.stop="deleteChat(c.id)" title="Удалить">
          <svg viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
            <path d="M3 6h18M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2"/>
          </svg>
        </button>
      </div>
      <div v-if="filtered.length === 0" class="chat-list__empty">Ничего не найдено</div>
    </div>
  </nav>
</template>
