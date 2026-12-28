<script>
/**
 * App.vue — корневой компонент SHam.
 *
 * Собирает sidebar, chat list, messages, composer и WS-слой.
 */
import { ref, onMounted } from 'vue';
import { debug } from './debug.js';
import { useChatStore } from './stores/chats.js';
import { useToolsStore } from './stores/tools.js';
import { useConfigStore } from './stores/config.js';
import { useWebSocket } from './composables/useWebSocket.js';
import { useApiClient } from './composables/useApiClient.js';
import ChatList from './components/ChatList.vue';
import Messages from './components/Messages.vue';
import Composer from './components/Composer.vue';

export default {
  name: 'App',
  components: { ChatList, Messages, Composer },
  setup() {
    const chatStore = useChatStore();
    const toolsStore = useToolsStore();
    const configStore = useConfigStore();
    const ws = useWebSocket(null, { configStore, onMessage: onWsMessage });
    const api = useApiClient({ configStore });

    const sending = ref(false);
    const search = ref('');

    async function createChat() {
      debug('App', 'createChat');
      await chatStore.createChat();
      if (chatStore.chats.length) {
        chatStore.setActiveChatId(chatStore.chats[0].id);
      }
    }

    async function sendMessage(payload) {
      debug('App', 'sendMessage', payload);
      sending.value = true;
      try {
        // payload = { text, images } от Composer; добавляем chatId у бэкенда.
        const msg = { chatId: chatStore.activeChatId, ...payload };
        ws.send({ type: 'chat', payload: msg });
      } finally {
        sending.value = false;
      }
    }

    function stop() {
      debug('App', 'stop', chatStore.activeChatId);
      ws.send({ type: 'stop', payload: { chatId: chatStore.activeChatId } });
    }

    function clicked(payload) {
      console.log('[App] send clicked:', payload);
    }

    // WebSocket-обработчик: синхронизация с UI.
    function onWsMessage(data) {
      debug('App', 'ws message', data?.type);
      if (!data) return;
      const p = data.payload || {};
      switch (data.type) {
        case 'chat_list': {
          // Частичный: заменили на полную перезагрузку через store.load().
          // Но если пришёл только список — подгружаем через API для надёжности.
          debug('App', 'chat_list', p.chats?.length);
          break;
        }
        case 'chat_history': {
          chatStore.setActiveChatId(p.chatId);
          chatStore.appendMessage(payloadMsg(p.chatId, p));
          break;
        }
        case 'assistant':
          chatStore.appendMessage(payloadMsg(p.chatId, p));
          break;
        case 'assistant_delta':
          chatStore.appendMessage(payloadMsg(p.chatId, p));
          break;
        case 'usage':
          debug('App', 'usage', p);
          break;
        case 'tool_call':
        case 'tool_result':
          debug('App', data.type, p);
          break;
        case 'error':
          debug('App', 'error', p);
          break;
        default:
          debug('App', 'unknown ws type', data.type);
      }
    }

    function payloadMsg(chatId, p) {
      return {
        id: p.id || chatId,
        role: p.role || 'assistant',
        content: p.text ?? '',
        ts: p.ts || '',
        reasoning: p.reasoning || '',
        images: p.images || [],
      };
    }

    onMounted(async () => {
      debug('App', 'mounted, loading config and chats');
      await configStore.load();
      await chatStore.load();
      debug('App', 'config and chats loaded', JSON.stringify({
        loading: configStore.loading,
        error: configStore.error?.message ?? configStore.error,
        chatCount: chatStore.chats.length,
        keys: Object.keys(configStore.config.value || {}),
      }));
    });

    return {
      chatStore, toolsStore, configStore, ws, sending, search,
      createChat, sendMessage, stop,
      onWsMessage,
    };
  },
};
</script>

<template>
  <div class="app">
    <aside class="sidebar">
      <div class="sidebar__header">
        <div class="brand">
          <div class="brand__logo">S</div>
          <div class="brand__name">Smart Hammer</div>
        </div>
        <button class="icon-btn" @click="createChat" title="Новый чат">+</button>
      </div>
      <div class="sidebar__search">
        <input type="text" v-model="search" placeholder="Поиск чатов…" />
      </div>
      <div class="sidebar__content">
        <ChatList :filter="search" />
      </div>
    </aside>
    <main class="main">
      <header class="topbar">
        <button class="icon-btn" title="Свернуть">‹</button>
        <span class="topbar__title">{{ chatStore.getActiveChat ? chatStore.getActiveChat.title : 'Чат' }}</span>
        <div class="conn" :class="ws.status">
          <span class="conn__dot"></span>
          <span class="conn__text">{{ ws.status === 'open' ? 'Онлайн' : 'Подключение…' }}</span>
        </div>

        <button class="icon-btn theme-toggle" id="btn-theme" title="Сменить тему" aria-label="Сменить тему">
          <svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
            <g class="theme-toggle__sun">
              <circle cx="12" cy="12" r="4"/>
              <path d="M12 2v2M12 20v2M4.9 4.9l1.4 1.4M17.7 17.7l1.4 1.4M2 12h2M20 12h2M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4"/>
            </g>
            <g class="theme-toggle__moon">
              <path d="M21 12.8A9 9 0 1 1 11.2 3a7 7 0 0 0 9.8 9.8z"/>
            </g>
          </svg>
        </button>
      </header>
      <Messages />
      <Composer :disabled="sending" @send="sendMessage" @stop="stop" @clicked="clicked" />
    </main>
  </div>
</template>
