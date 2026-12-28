/**
 * Component: ChatTree.
 *
 * Рекурсивное дерево папок чатов с фильтрацией списка чатов по folderId.
 * Читает папки через ApiClient (GET /api/folders[?parentId=]), чаты через store chats.
 * Поддерживает CREATE, DELETE, RENAME папок. Ошибки показываются пользователю.
 */
import { ref, computed, onMounted } from 'vue';
import { debug } from '../debug.js';
import { useChatStore } from '../stores/chats.js';
import { useApiClient } from '../composables/useApiClient.js';

/**
 * @typedef {Object} Folder
 * @property {string} id
 * @property {string} name
 * @property {string} [parentId]
 * @property {string} [created_at]
 */

/**
 * @typedef {Object} Chat
 * @property {string} id
 * @property {string} title
 * @property {string} [folderId]
 * @property {string} updated_at
 * @property {number} message_count
 */

/**
 * @typedef {Object} ApiResponse<T>
 * @property {T} data
 * @property {string} status
 */

export default {
  name: 'ChatTree',
  props: {
    api: { type: Object, default: null },
    rootName: { type: String, default: 'Корень' },
  },
  emits: ['folder-select', 'chat-select'],
  setup(props, { emit }) {
    const api = props.api ?? useApiClient();
    const store = useChatStore();

    const folders = ref([]);
    const chats = ref([]);
    const selectedFolderId = ref('root');
    const creating = ref(false);
    const deleting = ref(null);
    const errors = ref([]);

    const treeNodes = computed(() => buildTree(folders.value, props.rootName));

    const filteredChats = computed(() => {
      const folderId = selectedFolderId.value;
      if (!folderId) return store.chats;
      return store.chats.filter(c => c.folderId === folderId);
    });

    async function loadFolders(parentId) {
      debug('ChatTree.loadFolders', 'parentId=', parentId);
      try {
        errors.value = [];
        const query = parentId ? `?parentId=${encodeURIComponent(parentId)}` : '';
        const data = await api.get('/api/folders' + query);
        debug('ChatTree.loadFolders', 'raw response=', data);
        folders.value = Array.isArray(data) ? data : (data?.data ?? []);
        debug('ChatTree.loadFolders', 'folders count=', folders.value.length);
      } catch (e) {
        debug('ChatTree.loadFolders', 'error', e);
        errors.value.push({ message: e.message, level: 'error' });
      }
    }

    async function refreshTree() {
      debug('ChatTree.refreshTree', 'start');
      try {
        errors.value = [];
        await loadFolders('root');
        debug('ChatTree.refreshTree', 'ok');
      } catch (e) {
        debug('ChatTree.refreshTree', 'error', e);
        errors.value.push({ message: e.message, level: 'error' });
      }
    }

    async function createFolder() {
      debug('ChatTree.createFolder', 'selected=', selectedFolderId.value);
      try {
        errors.value = [];
        const name = prompt('Название папки:');
        if (!name || !name.trim()) return;
        const data = await api.post('/api/folders', { name: name.trim(), parentId: selectedFolderId.value });
        debug('ChatTree.createFolder', 'created=', data);
        folders.value = [...folders.value, data];
        creating.value = false;
      } catch (e) {
        debug('ChatTree.createFolder', 'error', e);
        errors.value.push({ message: e.message, level: 'error' });
      }
    }

    async function deleteFolder(id) {
      debug('ChatTree.deleteFolder', 'id=', id);
      try {
        errors.value = [];
        await api.del(`/api/folders/${id}`);
        folders.value = folders.value.filter(f => f.id !== id);
        if (selectedFolderId.value === id) selectedFolderId.value = 'root';
        debug('ChatTree.deleteFolder', 'ok');
      } catch (e) {
        debug('ChatTree.deleteFolder', 'error', e);
        errors.value.push({ message: e.message, level: 'error' });
      }
    }

    function selectFolder(id) {
      selectedFolderId.value = id;
      emit('folder-select', id);
    }

    function selectChat(id) {
      store.setActiveChatId(id);
      emit('chat-select', id);
    }

    function buildTree(list, rootName) {
      const root = { id: 'root', name: rootName, children: [] };
      const byId = new Map(list.map(f => [f.id, { ...f, children: [] }]));
      const roots = [];
      for (const f of list) {
        const node = byId.get(f.id);
        if (!node) continue;
        const parentId = f.parentId || 'root';
        const parent = parentId === 'root' ? root : byId.get(parentId);
        if (parent) parent.children.push(node);
        else roots.push(node);
      }
      return [root, ...roots];
    }

    function findNode(list, id) {
      for (const f of list) {
        if (f.id === id) return f;
        const found = findNode(f.children || [], id);
        if (found) return found;
      }
      return null;
    }

    function hasChildren(folder) {
      return Boolean(folder.children && folder.children.length > 0);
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

    onMounted(() => {
      debug('ChatTree.onMounted');
      loadFolders('root');
    });

    return {
      folders,
      treeNodes,
      chats: filteredChats,
      selectedFolderId,
      creating,
      deleting,
      errors,
      loadFolders,
      createFolder,
      deleteFolder,
      selectFolder,
      selectChat,
      refreshTree,
      formatSub,
      hasChildren,
      rootName,
    };
  },
};
</script>

<template>
  <div class="chat-tree">
    <div class="chat-tree__header">
      <span class="chat-tree__title">Папки</span>
      <button class="icon-btn tree-create" @click="createFolder" title="Создать папку">+</button>
      <button class="icon-btn tree-refresh" @click="refreshTree" title="Обновить дерево чатов">⟳</button>
    </div>

    <div class="chat-tree__error" v-if="errors.length">
      <div v-for="(err, i) in errors" :key="i" class="chat-tree__error-item">{{ err.message }}</div>
    </div>

    <div class="chat-tree__nodes">
      <div v-for="node in treeNodes" :key="node.id" class="tree-node">
        <div class="tree-item" :class="{ 'tree-item--folder': node.children?.length }" @click="selectFolder(node.id)">
          <span class="tree-icon" :class="hasChildren(node) ? 'tree-icon--expandable' : 'tree-icon--leaf'">
            <svg v-if="hasChildren(node)" viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
              <polygon points="8 5 19 12 8 19"/>
            </svg>
            <span v-else class="tree-icon__dot"></span>
          </span>
          <span class="tree-name">{{ node.name }}</span>
          <div class="tree-actions">
            <button class="icon-btn tree-remove" @click.stop="deleteFolder(node.id)" title="Удалить" :disabled="deleting === node.id">
              <svg viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
                <path d="M3 6h18M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2"/>
              </svg>
            </button>
          </div>
        </div>
        <div class="tree-children" v-if="node.children?.length">
          <ChatTreeNode :node="node" :depth="depth" :root-name="rootName" />
        </div>
      </div>
    </div>

    <div class="chat-list">
      <div class="chat-list__header">
        <span class="chat-list__title">Чаты {{ selectedFolderId === 'root' ? '(все)' : '' }}</span>
        <button class="icon-btn tree-create" @click="createFolder" title="Создать чат">+</button>
      </div>
      <div class="chat-list__items">
        <div
          v-for="c in chats"
          :key="c.id"
          class="chat-item"
          :class="{ active: store.activeChatId === c.id }"
          @click="selectChat(c.id)"
        >
          <div class="chat-item__body">
            <div class="chat-item__title">{{ c.title }}</div>
            <div class="chat-item__sub">{{ formatSub(c.updated_at) }}</div>
          </div>
        </div>
        <div v-if="chats.length === 0" class="chat-list__empty">Ничего не найдено</div>
      </div>
    </div>
  </div>
</template>
