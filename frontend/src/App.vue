<script setup>
/**
 * App.vue — корневой компонент: сайдбар, экраны (чат / инструменты / настройки).
 *
 * Связывает хранилища с WebSocket: адрес берётся из конфига (stores/config.js),
 * входящие события уходят в chatStore.handleWsMessage, исходящие — через ws.send.
 */
import { computed, onMounted, ref } from 'vue';
import { useConfigStore } from './stores/config.js';
import { useChatStore } from './stores/chats.js';
import { useFoldersStore } from './stores/folders.js';
import { useWebSocket } from './composables/useWebSocket.js';
import { useTheme } from './composables/useTheme.js';
import { debug } from './debug.js';
import AppSidebar from './components/AppSidebar.vue';
import MessageList from './components/MessageList.vue';
import ComposerInput from './components/ComposerInput.vue';
import UsageMeter from './components/UsageMeter.vue';
import ConnectionPill from './components/ConnectionPill.vue';
import ToolsView from './components/ToolsView.vue';
import SettingsView from './components/SettingsView.vue';
import Icon from './components/Icon.vue';

const configStore = useConfigStore();
const chatStore = useChatStore();
const foldersStore = useFoldersStore();
const { theme, toggleTheme } = useTheme();

const sidebarOpen = ref(typeof window === 'undefined' ? true : window.innerWidth > 900);
const booting = ref(true);
const composer = ref(null);
/** Текущий экран: 'chat' | 'tools' | 'settings'. */
const view = ref('chat');

const ws = useWebSocket({
  getUrl: () => (configStore.loaded ? configStore.wsUrl : null),
  autoConnect: false,
  onMessage: (msg) => chatStore.handleWsMessage(msg),
  onClose: () => chatStore.handleWsClose(),
  // После обрыва стрим уже не продолжится (события шли старому clientId) —
  // перечитываем историю активного чата, чтобы увидеть сохранённый ответ.
  onReconnect: () => {
    if (chatStore.activeChatId) chatStore.loadHistory(chatStore.activeChatId);
  },
});
chatStore.setSender(ws.send);

const wsStatus = ws.status;            // ref верхнего уровня — в шаблоне раскрывается автоматически
const connected = computed(() => wsStatus.value === 'open');
const bootError = computed(() => configStore.error?.message || (chatStore.chats.length === 0 && chatStore.error?.message) || '');

const isChat = computed(() => view.value === 'chat');
const title = computed(() => {
  if (view.value === 'tools') return 'Инструменты';
  if (view.value === 'settings') return 'Настройки';
  return chatStore.activeChat?.title || 'Новый чат';
});
const messageCount = computed(() => chatStore.activeChat?.message_count ?? 0);

async function boot() {
  booting.value = true;
  debug('App', 'boot');
  await Promise.all([configStore.load(), configStore.loadCwd()]);
  ws.connect();
  await chatStore.loadChats();

  // Восстанавливаем последний открытый чат, если он ещё существует.
  const remembered = chatStore.activeChatId;
  if (remembered && chatStore.chats.some((c) => c.id === remembered)) {
    chatStore.selectChat(remembered);
  } else {
    chatStore.selectChat(chatStore.chats[0]?.id ?? null);
  }
  booting.value = false;
  composer.value?.focus();
}

function navigate(target) {
  view.value = target;
  if (window.innerWidth <= 900) sidebarOpen.value = false;
  if (target === 'chat') composer.value?.focus();
}

async function newChat() {
  // Не плодим пустые чаты: если текущий пуст — просто фокусируем ввод.
  const active = chatStore.activeChat;
  if (active && !active.message_count && !chatStore.activeMessages.length && !chatStore.streaming) {
    navigate('chat');
    return;
  }
  // Новый чат попадает в выбранную папку (или в корень).
  const folderId = foldersStore.selectedId === foldersStore.ALL_ID ? foldersStore.ROOT_ID : foldersStore.selectedId;
  await chatStore.createChat({ folderId });
  navigate('chat');
}

function onSuggest(text) {
  composer.value?.setText(text);
}

onMounted(boot);
</script>

<template>
  <div class="app" :class="{ 'app--sidebar-open': sidebarOpen }">
    <AppSidebar :open="sidebarOpen" :view="view" @close="sidebarOpen = false" @new-chat="newChat" @navigate="navigate" />
    <div v-if="sidebarOpen" class="app__backdrop" @click="sidebarOpen = false"></div>

    <main class="main" :class="{ 'main--page': !isChat }">
      <header class="topbar">
        <button class="icon-btn topbar__menu" type="button" title="Панель чатов" @click="sidebarOpen = !sidebarOpen">
          <Icon name="menu" :size="18" />
        </button>
        <button v-if="!isChat" class="icon-btn" type="button" title="Назад к чату" @click="navigate('chat')">
          <Icon name="arrowLeft" :size="18" />
        </button>
        <div class="topbar__title">
          <span class="topbar__name">{{ title }}</span>
          <span v-if="isChat && messageCount" class="topbar__meta">{{ messageCount }} сообщ.</span>
        </div>
        <div class="topbar__spacer"></div>
        <UsageMeter v-if="isChat && chatStore.usage" :usage="chatStore.usage" />
        <ConnectionPill :status="wsStatus" @retry="ws.reconnect" />
        <button class="icon-btn" type="button" :title="theme === 'dark' ? 'Включить светлую тему' : 'Включить тёмную тему'" @click="toggleTheme">
          <Icon :name="theme === 'dark' ? 'sun' : 'moon'" :size="18" />
        </button>
      </header>

      <template v-if="!isChat">
        <ToolsView v-if="view === 'tools'" />
        <SettingsView v-else-if="view === 'settings'" />
      </template>

      <div v-else-if="booting" class="boot">
        <span class="spinner"></span> Подключение к SHam…
      </div>
      <div v-else-if="bootError && !chatStore.chats.length" class="boot boot--error">
        <Icon name="alert" :size="18" />
        <div>
          <div class="boot__title">Не удалось подключиться к серверу</div>
          <div class="boot__text">{{ bootError }}</div>
          <button class="btn btn--primary btn--sm" type="button" @click="boot">Повторить</button>
        </div>
      </div>

      <template v-else>
        <MessageList @suggest="onSuggest" />
        <ComposerInput
          ref="composer"
          :connected="connected"
          :streaming="chatStore.streaming"
          @send="chatStore.sendMessage"
          @stop="chatStore.stopGeneration"
        />
      </template>
    </main>
  </div>
</template>
