<script setup>
/**
 * AppSidebar — левая панель: бренд, новый чат, поиск, дерево папок, список чатов,
 * навигация (Чат / Инструменты / Настройки), рабочая директория агента.
 */
import { computed, ref, watch } from 'vue';
import { useChatStore } from '../stores/chats.js';
import { useConfigStore } from '../stores/config.js';
import { useFoldersStore } from '../stores/folders.js';
import { formatChatWhen } from '../utils/format.js';
import Icon from './Icon.vue';
import ChatListItem from './ChatListItem.vue';
import WorkingDirectory from './WorkingDirectory.vue';
import FolderTree from './FolderTree.vue';

const props = defineProps({
  open: { type: Boolean, default: true },
  view: { type: String, default: 'chat' },
});
const emit = defineEmits(['close', 'new-chat', 'navigate']);

const chatStore = useChatStore();
const configStore = useConfigStore();
const foldersStore = useFoldersStore();
const search = ref('');

const filteredChats = computed(() => {
  const q = search.value.trim().toLowerCase();
  // Поиск ищет по всем чатам, иначе — только в выбранной папке.
  const list = q ? chatStore.chats : foldersStore.visibleChats;
  if (!q) return list;
  return list.filter((c) => (c.title || '').toLowerCase().includes(q));
});

const folderLabel = computed(() => {
  if (foldersStore.selectedId === foldersStore.ALL_ID) return 'Все чаты';
  const node = foldersStore.byId[foldersStore.selectedId];
  return node?.name || 'Папка';
});

const navItems = [
  { id: 'chat', label: 'Чат', icon: 'chat' },
  { id: 'tools', label: 'Инструменты', icon: 'wrench' },
  { id: 'settings', label: 'Настройки', icon: 'settings' },
];

// Закрываем панель на узких экранах при выборе чата или смене экрана.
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

    <FolderTree />

    <nav class="chat-list" aria-label="Список чатов">
      <div class="chat-list__head">
        <span class="chat-list__title">{{ search ? 'Результаты поиска' : folderLabel }}</span>
        <span class="chat-list__total">{{ filteredChats.length }}</span>
      </div>
      <div v-if="chatStore.listLoading && !chatStore.chats.length" class="chat-list__note">Загрузка…</div>
      <div v-else-if="!filteredChats.length" class="chat-list__note">
        {{ search ? 'Ничего не найдено' : 'В этой папке чатов нет.' }}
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

    <nav class="side-nav" aria-label="Разделы">
      <button
        v-for="item in navItems"
        :key="item.id"
        class="side-nav__item"
        :class="{ 'side-nav__item--active': props.view === item.id }"
        type="button"
        @click="emit('navigate', item.id)"
      >
        <Icon :name="item.icon" :size="16" />
        <span>{{ item.label }}</span>
      </button>
    </nav>

    <div class="sidebar__footer">
      <WorkingDirectory />
    </div>
  </aside>
</template>
