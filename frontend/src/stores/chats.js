/**
 * Store: chats.
 *
 * Управление списком чатов и выбранным чатом.
 * Синхронизация с бэкендом:
 *   GET    /api/chats              -> список
 *   POST   /api/chats              -> создать
 *   DELETE /api/chats/:id          -> удалить
 *   GET    /api/chats/:id          -> полный чат (маркер)
 *   GET    /api/chats/:id/messages?before=&limit= -> пагинированная история
 * WS-канал (WebSocketServer): chat_list / chat_history / assistant / assistant_delta / usage / tool_* / error
 */
import { debug } from '../debug.js';
import { defineStore } from 'pinia';
import { ref } from 'vue';
import { useApiClient } from '../composables/useApiClient.js';
import { useConfigStore } from './config.js';

export const useChatStore = defineStore('chats', () => {
  const configStore = useConfigStore();
  const chats = ref([]);
  const activeChatId = ref(null);
  const activeMessages = ref([]);
  const loading = ref(false);
  const error = ref(null);

  debug('ChatStore', 'created');

  async function load() {
    debug('ChatStore.load', 'start');
    try {
      const api = useApiClient({ configStore });
      const data = await api.get('/api/chats');
      debug('ChatStore.load', 'raw=', data);
      const arr = Array.isArray(data) ? data : (data?.chats ?? []);
      chats.value = Array.isArray(arr) ? arr : [];
      debug('ChatStore.load', 'ok', chats.value.length);
    } catch (e) {
      debug('ChatStore.load', 'error', e);
      throw e;
    }
  }

  async function createChat() {
    debug('ChatStore.createChat', 'start');
    try {
      const api = useApiClient({ configStore });
      const data = await api.post('/api/chats', {});
      debug('ChatStore.createChat', 'raw=', data);
      const arr = Array.isArray(data) ? data : (data?.chats ?? []);
      if (Array.isArray(arr) && arr.length) setChats(arr);
      debug('ChatStore.createChat', 'ok', chats.value.length);
    } catch (e) {
      debug('ChatStore.createChat', 'error', e);
      throw e;
    }
  }

  async function loadMessages(chatId) {
    debug('ChatStore.loadMessages', 'chatId=', chatId);
    try {
      const api = useApiClient({ configStore });
      const data = await api.get('/api/chats/' + chatId + '/messages');
      debug('ChatStore.loadMessages', 'raw=', data);
      if (data && data.messages) {
        activeMessages.value = data.messages;
      }
    } catch (e) {
      debug('ChatStore.loadMessages', 'error', e);
      throw e;
    }
  }

  function setActiveChatId(id) {
    debug('ChatStore.setActiveChatId', 'id=', id);
    activeChatId.value = id;
    if (id) loadMessages(id);
  }

  function setActiveMessages(messages) {
    debug('ChatStore.setActiveMessages', 'count=', messages?.length);
    activeMessages.value = messages;
  }

  function appendMessage(msg) {
    debug('ChatStore.appendMessage', msg);
    activeMessages.value = [...activeMessages.value, msg];
  }

  function clearMessages() {
    debug('ChatStore.clearMessages');
    activeMessages.value = [];
  }

  function setChats(list) {
    debug('ChatStore.setChats', 'count=', list.length);
    chats.value = list;
  }

  function getActiveChat() {
    const c = chats.value.find(c => c.id === activeChatId.value);
    debug('ChatStore.getActiveChat', 'found=', !!c, 'id=', activeChatId.value);
    return c;
  }

  async function deleteChat(id) {
    debug('ChatStore.deleteChat', 'id=', id);
    try {
      const api = useApiClient({ configStore });
      const data = await api.del('/api/chats/' + id);
      debug('ChatStore.deleteChat', 'raw=', data);
      if (data && data.ok === false) {
        throw new Error(data.error || 'delete failed');
      }
      chats.value = chats.value.filter(c => c.id !== id);
      return true;
    } catch (e) {
      debug('ChatStore.deleteChat', 'error', e);
      throw e;
    }
  }

  return {
    chats, activeMessages, loading, error,
    load, createChat, loadMessages,
    setActiveChatId, setActiveMessages, appendMessage, clearMessages,
    setChats, getActiveChat, deleteChat,
  };
});
