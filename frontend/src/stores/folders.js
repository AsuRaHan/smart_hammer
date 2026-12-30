/**
 * Store: folders — дерево папок чатов (HTTP /api/folders, см. HttpServer.cpp).
 *
 *   GET    /api/folders?parentId=            → { folders: [{id,name,parentId,...}] + виртуальный root }
 *   POST   /api/folders?parentId= {name}     → 201 folder
 *   PATCH  /api/folders/:id {name}           → { ok }
 *   DELETE /api/folders/:id                  → { ok }
 *   POST   /api/folders/:id/moves {chatId, folderId} → { ok }
 *
 * Дети папки подгружаются лениво при раскрытии; список чатов приходит из
 * chatStore (у чата есть folderId), счётчики считаются на клиенте.
 */
import { computed, reactive, ref } from 'vue';
import { defineStore } from 'pinia';
import { ApiClient } from '../api/client.js';
import { debug } from '../debug.js';
import { useChatStore } from './chats.js';
import {
  ROOT_ID, ALL_ID, normalizeFolderId, childFoldersFromResponse, countByFolder, flattenTree,
} from '../utils/folderTree.js';

const api = new ApiClient();

export const useFoldersStore = defineStore('folders', () => {
  const chatStore = useChatStore();

  const byId = reactive({
    [ROOT_ID]: { id: ROOT_ID, name: 'Корень', children: [], loaded: false },
  });
  const expanded = reactive({ [ROOT_ID]: true });
  const loading = reactive({});          // parentId → идёт запрос
  const selectedId = ref(ALL_ID);        // 'all' | 'root' | <folderId>
  const error = ref(null);

  const counts = computed(() => countByFolder(chatStore.chats));
  const rootChildren = computed(() => byId[ROOT_ID].children.map((id) => byId[id]).filter(Boolean));
  /** Все известные (загруженные) папки вглубь — для меню «Переместить в папку». */
  const flat = computed(() => flattenTree(byId, ROOT_ID));

  /** Чаты, попадающие в текущий выбор сайдбара. */
  const visibleChats = computed(() => {
    if (selectedId.value === ALL_ID) return chatStore.chats;
    const id = normalizeFolderId(selectedId.value);
    return chatStore.chats.filter((c) => normalizeFolderId(c.folderId) === id);
  });

  function isLoading(id) { return Boolean(loading[id]); }
  function isExpanded(id) { return Boolean(expanded[id]); }

  async function loadChildren(parentId = ROOT_ID) {
    const parent = byId[parentId];
    if (!parent || parent.loaded || loading[parentId]) return;
    loading[parentId] = true;
    try {
      const data = await api.get('/folders', { parentId });
      const children = childFoldersFromResponse(data);
      for (const f of children) {
        if (!byId[f.id]) byId[f.id] = { ...f, children: [], loaded: false };
        else Object.assign(byId[f.id], f);
      }
      parent.children = children.map((f) => f.id);
      parent.loaded = true;
      error.value = null;
    } catch (e) {
      error.value = e;
      debug('FoldersStore', 'loadChildren failed', e?.message);
    } finally {
      delete loading[parentId];
    }
  }

  /** Раскрыть узел (и подгрузить детей, если ещё не загружены). */
  async function toggle(id) {
    if (expanded[id]) {
      delete expanded[id];
      return;
    }
    expanded[id] = true;
    await loadChildren(id);
  }

  function select(id) {
    selectedId.value = id || ALL_ID;
  }

  async function create(name, parentId = ROOT_ID) {
    const clean = String(name || '').trim();
    if (!clean) return null;
    const pid = normalizeFolderId(parentId);
    const folder = await api.post('/folders', { name: clean }, { parentId: pid });
    const id = folder?.id;
    if (!id) return null;
    byId[id] = { id, name: folder.name || clean, created_at: folder.created_at || '', updated_at: folder.updated_at || '', children: [], loaded: true };
    const parent = byId[pid] ?? byId[ROOT_ID];
    if (!parent.loaded) await loadChildren(pid);
    if (!parent.children.includes(id)) parent.children.push(id);
    expanded[pid] = true;
    return byId[id];
  }

  async function rename(id, name) {
    const clean = String(name || '').trim();
    if (!clean || !byId[id]) return false;
    const res = await api.patch(`/folders/${encodeURIComponent(id)}`, { name: clean });
    if (res?.ok) byId[id].name = clean;
    return Boolean(res?.ok);
  }

  async function remove(id) {
    if (!id || id === ROOT_ID || !byId[id]) return false;
    const parentId = findParentId(id) ?? ROOT_ID;
    const res = await api.del(`/folders/${encodeURIComponent(id)}`);
    if (!res?.ok) return false;
    const parent = byId[parentId];
    if (parent) parent.children = parent.children.filter((c) => c !== id);
    deleteSubtree(id);
    if (selectedId.value === id) selectedId.value = ALL_ID;
    // Бэкенд при удалении папки переносит её чаты в корень — обновляем список.
    await chatStore.loadChats();
    return true;
  }

  function findParentId(id) {
    for (const node of Object.values(byId)) {
      if (node.children?.includes(id)) return node.id;
    }
    return null;
  }

  function deleteSubtree(id) {
    const node = byId[id];
    if (!node) return;
    for (const child of node.children || []) deleteSubtree(child);
    delete byId[id];
    delete expanded[id];
  }

  /** Перенос чата в папку. */
  async function moveChat(chatId, folderId) {
    const target = normalizeFolderId(folderId);
    const res = await api.post(`/folders/${encodeURIComponent(target)}/moves`, { chatId, folderId: target });
    if (res?.ok) {
      const chat = chatStore.chats.find((c) => c.id === chatId);
      if (chat) chat.folderId = target;
      await chatStore.loadChats();
    }
    return Boolean(res?.ok);
  }

  return {
    byId, expanded, selectedId, error, counts, rootChildren, flat, visibleChats,
    isLoading, isExpanded, loadChildren, toggle, select, create, rename, remove, moveChat,
    ROOT_ID, ALL_ID,
  };
});
