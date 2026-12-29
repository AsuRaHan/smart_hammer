/**
 * Store: chats.
 *
 * Управление списком чатов и выбранным чатом, а также деревом папок чатов.
 * Синхронизация с бэкендом:
 *   GET    /api/chats              -> список (каждый чат несёт folderId)
 *   POST   /api/chats              -> создать
 *   DELETE /api/chats/:id          -> удалить
 *   GET    /api/chats/:id          -> полный чат (маркер)
 *   GET    /api/chats/:id/messages?before=&limit= -> пагинированная история
 *   GET    /api/folders[?parentId=]  -> дерево папок
 *   POST   /api/folders            -> создать папку
 *   PATCH  /api/folders/:id        -> переименовать
 *   DELETE /api/folders/:id        -> удалить папку
 *   POST   /api/folders/:id/moves  body={chatId} -> перенести чат в папку
 * WS-канал (WebSocketServer): chat_list / chat_history / assistant / assistant_delta / usage / tool_* / error
 */
import { debug } from '../debug.js';
import { defineStore } from 'pinia';
import { ref } from 'vue';
import { useApiClient } from '../composables/useApiClient.js';
import { useConfigStore } from './config.js';
import { loadFolders, createFolder, renameFolder, deleteFolder, moveChat } from '../api/folders.js';

export const useChatStore = defineStore('chats', () => {
  const configStore = useConfigStore();
  const chats = ref([]);
  const activeChatId = ref(null);
  const activeMessages = ref([]);
  const loading = ref(false);
  const error = ref(null);

  // --- Папки ---
  const folders = ref([]);
  const selectedFolderId = ref('root');
  const loadingFolders = ref(false);
  const folderError = ref(null);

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

  /**
   * Перезагрузить список чатов для текущей выбранной папки.
   * GET /api/chats не поддерживает фильтр по папке, поэтому — полный сброс.
   */
  async function loadChatsForFolder() {
    debug('ChatStore.loadChatsForFolder', 'folderId=', selectedFolderId.value);
    await load();
    syncChatsToFolders();
  }

  /**
   * Создать чат в выбранной папке (или в корне, если папка не выбрана).
   * folderId передаётся бэкенду в теле POST /api/chats.
   */
  async function createChatInFolder() {
    debug('ChatStore.createChatInFolder', 'folderId=', selectedFolderId.value);
    try {
      const api = useApiClient({ configStore });
      const data = await api.post('/api/chats', { folderId: selectedFolderId.value });
      debug('ChatStore.createChatInFolder', 'raw=', data);
      const arr = Array.isArray(data) ? data : (data?.chats ?? []);
      if (Array.isArray(arr) && arr.length) setChats(arr);
      return chats.value[0]?.id ?? null;
    } catch (e) {
      debug('ChatStore.createChatInFolder', 'error', e);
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

  function upsertMessage(msg) {
    debug('ChatStore.upsertMessage', msg);
    const idx = activeMessages.value.findIndex(m => m.id === msg.id);
    if (idx >= 0) activeMessages.value[idx] = msg;
    else activeMessages.value.push(msg);
  }

  function clearMessages() {
    debug('ChatStore.clearMessages');
    activeMessages.value = [];
  }

  function setChats(list) {
    debug('ChatStore.setChats', 'count=', list.length);
    chats.value = list;
  }

  /**
   * Обновить у каждого чата поле folderId из актуального списка папок.
   * Используется после изменения дерева папок, чтобы чаты корректно
   * отображались в выбранной папке без отдельного API-запроса.
   */
  function syncChatsToFolders() {
    const folderIds = new Set(folders.value.map(f => f.id));
    chats.value.forEach(c => {
      if (!folderIds.has(c.folderId)) c.folderId = 'root';
    });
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

  // --- Папки: загрузка дерева ---
  async function loadFoldersAction() {
    debug('ChatStore.loadFolders', 'start');
    loadingFolders.value = true;
    folderError.value = null;
    try {
      const api = useApiClient({ configStore });
      const data = await loadFolders(api, 'root');
      debug('ChatStore.loadFolders', 'ok', data.length);
      // data — плоский список; берём только узлы уровня 1 (у них нет parentId).
      folders.value = data.filter(f => !f.parentId);
      syncChatsToFolders();
    } catch (e) {
      debug('ChatStore.loadFolders', 'error', e);
      folderError.value = e;
    } finally {
      loadingFolders.value = false;
    }
  }

  // --- Папки: CRUD ---
  async function createFolderAction(name, parentId = 'root') {
    debug('ChatStore.createFolder', 'parentId=', parentId);
    try {
      const api = useApiClient({ configStore });
      const folder = await createFolder(api, name, parentId);
      debug('ChatStore.createFolder', 'ok', folder.id);
      await loadFoldersAction();
      return folder;
    } catch (e) {
      debug('ChatStore.createFolder', 'error', e);
      throw e;
    }
  }

  async function renameFolderAction(id, name) {
    debug('ChatStore.renameFolder', 'id=', id);
    try {
      const api = useApiClient({ configStore });
      await renameFolder(api, id, name);
      debug('ChatStore.renameFolder', 'ok');
      await loadFoldersAction();
      return true;
    } catch (e) {
      debug('ChatStore.renameFolder', 'error', e);
      throw e;
    }
  }

  async function deleteFolderAction(id) {
    debug('ChatStore.deleteFolder', 'id=', id);
    try {
      const api = useApiClient({ configStore });
      await deleteFolder(api, id);
      debug('ChatStore.deleteFolder', 'ok');
      await loadFoldersAction();
      if (selectedFolderId.value === id) selectedFolderId.value = 'root';
      return true;
    } catch (e) {
      debug('ChatStore.deleteFolder', 'error', e);
      throw e;
    }
  }

  /**
   * Перенести выбранный чат в папку. folderId 'root' означает перенос в корень.
   * @param {string} chatId
   * @param {string} folderId
   */
  async function moveChatToFolder(chatId, folderId) {
    debug('ChatStore.moveChatToFolder', 'chatId=', chatId, 'folderId=', folderId);
    try {
      const api = useApiClient({ configStore });
      await moveChat(api, chatId, folderId);
      debug('ChatStore.moveChatToFolder', 'ok');
      // Обновляем локально и перезагружаем список чатов для выбранной папки.
      chats.value.forEach(c => { if (c.id === chatId) c.folderId = folderId; });
      syncChatsToFolders();
      return true;
    } catch (e) {
      debug('ChatStore.moveChatToFolder', 'error', e);
      throw e;
    }
  }

  return {
    chats, activeMessages, loading, error,
    folders, selectedFolderId, loadingFolders, folderError,
    load, createChatInFolder, loadMessages,
    setActiveChatId, setActiveMessages, appendMessage, clearMessages,
    setChats, getActiveChat, deleteChat,
    loadChatsForFolder, createChatInFolder, syncChatsToFolders,
    loadFoldersAction, createFolderAction, renameFolderAction, deleteFolderAction,
    moveChatToFolder,
  };
});
