<script setup>
/**
 * AppSidebar — левая панель: бренд, новый чат, поиск, список чатов,
 * рабочая директория агента.
 */
import { computed, ref, watch } from 'vue';
import { useChatStore } from '../stores/chats.js';
import { useConfigStore } from '../stores/config.js';
import { formatChatWhen } from '../utils/format.js';
import Icon from './Icon.vue';
import ChatListItem from './ChatListItem.vue';
import WorkingDirectory from './WorkingDirectory.vue';

const props = defineProps({
  open: { type: Boolean, default: true },
});
const emit = defineEmits(['close', 'new-chat']);

const chatStore = useChatStore();
const configStore = useConfigStore();
const search = ref('');

const filteredChats = computed(() => {
  const q = search.value.trim().toLowerCase();
  const list = chatStore.chats;
  if (!q) return list;
  return list.filter((c) => (c.title || '').toLowerCase().includes(q));
});

// Закрываем панель на узких экранах при выборе чата.
watch(() => chatStore.activeChatId, () => {
  if (window.innerWidth <= 900) emit('close');
});
</script>

<template>
  <aside class="sidebar" :class="{ 'sidebar--open': props.open }">
    <div class="sidebar__header">
      <div class="brand">
        <div class="brand__logo">S</div>
        <div class="brand__text">
          <div class="brand__name">{{ configStore.appName }}</div>
          <div v-if="configStore.appVersion" class="brand__version">v{{ configStore.appVersion }}</div>
        </div>
      </div>
      <button class="icon-btn sidebar__close" title="Закрыть панель" @click="emit('close')">
        <Icon name="x" :size="18" />
      </button>
    </div>

    <button class="new-chat" @click="emit('new-chat')">
      <Icon name="plus" :size="16" />
      <span>Новый чат</span>
    </button>

    <div class="search">
      <Icon name="search" :size="15" />
      <input v-model="search" type="search" placeholder="Поиск чатов…" aria-label="Поиск чатов" />
    </div>

    <nav class="chat-list" aria-label="Список чатов">
      <div v-if="chatStore.listLoading && !chatStore.chats.length" class="chat-list__note">Загрузка…</div>
      <div v-else-if="!filteredChats.length" class="chat-list__note">
        {{ search ? 'Ничего не найдено' : 'Чатов пока нет. Начните с нового.' }}
      </div>
      <ChatListItem
        v-for="chat in filteredChats"
        :key="chat.id"
        :chat="chat"
        :active="chat.id === chatStore.activeChatId"
        :when="formatChatWhen(chat.updated_at)"
        :streaming="Boolean(chatStore.messagesByChat[chat.id]?.some?.((t) => t.streaming))"
        @select="chatStore.selectChat(chat.id)"
        @delete="chatStore.deleteChat(chat.id)"
      />
    </nav>

    <div class="sidebar__footer">
      <WorkingDirectory />
    </div>
  </aside>
</template>
