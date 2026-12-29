<script>
/**
 * Component: ChatTree.
 *
 * Дерево папок чатов в sidebar с мышечным перетаскиванием чатов в папки.
 *
 * Структура:
 *   - заголовок: кнопки создания/обновления папок, кнопка refresh;
 *   - узлы папок: иерархия через parentId (отображаем только корневые);
 *   - список чатов выбранной папки с перетаскиванием чата в другую папку.
 *
 * Логика DnD (mouse events, без HTML5 DnD):
 *   mousedown на чате -> drag; mousemove -> подсказка целевой папки; mouseup -> moveChatToFolder.
 */
import { ref, computed, onMounted, onUnmounted } from 'vue';
import { debug } from '../debug.js';
import { useChatStore } from '../stores/chats.js';
import { useApiClient } from '../composables/useApiClient.js';

export default {
  name: 'ChatTree',
  props: {
    api: { type: Object, default: null },
    rootName: { type: String, default: 'Корень' },
  },
  emits: ['chat-select'],
  setup(props, { emit }) {
    const store = useChatStore();
    const api = props.api ?? useApiClient();

    const folders = computed(() => store.folders);
    const selectedFolderId = computed(() => store.selectedFolderId);
    const loadingFolders = computed(() => store.loadingFolders);
    const errors = computed(() => store.folderError ? [{ message: store.folderError.message, level: 'error' }] : []);

    const chats = computed(() => {
      const folderId = selectedFolderId.value;
      if (!folderId) return store.chats;
      return store.chats.filter(c => c.folderId === folderId);
    });

    // --- DnD state ---
    const draggedChatId = ref(null);
    const draggedFolderId = ref(null);
    const dragPreview = ref(null);
    const dragOffset = ref({ x: 0, y: 0 });
    const dragHoverFolderId = ref(null);
    let dragListenerActive = false;

    function hasChildren(folder) {
      return Boolean(folder.children && folder.children.length > 0);
    }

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

    // --- CRUD папок ---
    async function createFolder() {
      try {
        const name = prompt('Название папки:');
        if (!name || !name.trim()) return;
        await store.createFolderAction(name.trim(), selectedFolderId.value);
      } catch (e) {
        debug('ChatTree.createFolder', 'error', e);
      }
    }

    async function createChat() {
      debug('ChatTree.createChat');
      await store.createChatInFolder();
      if (store.chats.length) {
        store.setActiveChatId(store.chats[0].id);
      }
    }

    async function deleteFolder(id) {
      try {
        await store.deleteFolderAction(id);
      } catch (e) {
        debug('ChatTree.deleteFolder', 'error', e);
      }
    }

    async function refreshTree() {
      try {
        await store.loadFoldersAction();
      } catch (e) {
        debug('ChatTree.refreshTree', 'error', e);
      }
    }

    function selectFolder(id) {
      store.selectedFolderId.value = id;
      store.loadChatsForFolder();
    }

    function selectChat(id) {
      store.setActiveChatId(id);
      emit('chat-select', id);
    }

    function deleteChat(id) {
      store.deleteChat(id);
    }

    // --- DnD handlers ---
    function isDraggable(c) {
      return Boolean(c && c.id && c.title);
    }

    function onChatMouseDown(e, c) {
      if (!isDraggable(c)) return;
      e.preventDefault();
      draggedChatId.value = c.id;
      draggedFolderId.value = selectedFolderId.value;
      dragPreview.value = { id: c.id, title: c.title };
      dragOffset.value = { x: 0, y: 0 };
      dragHoverFolderId.value = null;
      dragListenerActive = true;
      document.addEventListener('mousemove', onDragMove);
      document.addEventListener('mouseup', onDragEnd);
      // Фокус + скролл
      window.scrollTo({ top: Math.max(0, e.clientY - 120), left: 0 });
    }

    function onDragMove(e) {
      if (!draggedChatId.value) return;
      const rect = document.createElement('div');
      rect.style.cssText = `
        position: fixed;
        left: ${e.clientX + 6}px;
        top: ${e.clientY + 6}px;
        background: rgba(37,99,235,0.18);
        border: 1px dashed rgba(37,99,235,0.6);
        color: #1d4ed8;
        padding: 6px 10px;
        border-radius: 8px;
        font-size: 13px;
        pointer-events: none;
        z-index: 9999;
        white-space: nowrap;
      `;
      document.body.appendChild(rect);
      dragPreview.value = { id: draggedChatId.value, title: dragPreview.value.title };
      dragOffset.value = { x: e.clientX + 6, y: e.clientY + 6 };

      // Целевая папка = узел под курсором (если рядом)
      const el = document.elementFromPoint(e.clientX, e.clientY);
      let targetFolderId = null;
      if (el) {
        let node = el.closest('.tree-folder-node');
        while (node && node !== document.body) {
          const fid = node.dataset.folderId;
          if (fid) { targetFolderId = fid; break; }
          node = node.parentElement;
        }
      }
      dragHoverFolderId.value = targetFolderId;

      // Подсветка узла папки над курсором
      const nodes = document.querySelectorAll('.tree-folder-node');
      nodes.forEach(n => n.classList.remove('dnd-over-folder'));
      if (targetFolderId) {
        const n = document.querySelector(`.tree-folder-node[data-folder-id="${targetFolderId}"]`);
        if (n) n.classList.add('dnd-over-folder');
      }
    }

    function onDragEnd(e) {
      if (!dragListenerActive) return;
      dragListenerActive = false;
      document.removeEventListener('mousemove', onDragMove);
      document.removeEventListener('mouseup', onDragEnd);
      if (dragPreview.value) {
        document.body.removeChild(dragPreview.value);
        dragPreview.value = null;
      }
      const targetFolderId = dragHoverFolderId.value;
      if (targetFolderId && targetFolderId !== draggedFolderId.value) {
        debug('ChatTree.drop', 'chat=', draggedChatId.value, 'targetFolder=', targetFolderId);
        store.moveChatToFolder(draggedChatId.value, targetFolderId)
          .then(() => {
            selectFolder(targetFolderId);
          })
          .catch(err => debug('ChatTree.drop error', err));
      }
      draggedChatId.value = null;
      draggedFolderId.value = null;
      dragHoverFolderId.value = null;
    }

    onMounted(() => {
      debug('ChatTree.onMounted');
    });

    return {
      folders,
      selectedFolderId,
      loadingFolders,
      errors,
      chats,
      rootName,
      createFolder,
      createChat,
      deleteFolder,
      refreshTree,
      selectFolder,
      selectChat,
      deleteChat,
      hasChildren,
      initials,
      formatSub,
      dragPreview,
      dragHoverFolderId,
      onChatMouseDown,
    };
  },
};
</script>

<template>
  <div class="chat-tree">
    <div class="chat-tree__header">
      <span class="chat-tree__title">Папки</span>
      <button class="icon-btn tree-create" @click="createFolder" title="Создать папку">+</button>
      <button class="icon-btn tree-refresh" @click="refreshTree" title="Обновить" :disabled="loadingFolders">⟳</button>
    </div>

    <div class="chat-tree__error" v-if="errors.length">
      <div v-for="(err, i) in errors" :key="i" class="chat-tree__error-item">{{ err.message }}</div>
    </div>

    <div class="chat-tree__nodes">
      <div v-for="node in folders" :key="node.id" class="tree-node">
        <div
          class="tree-item"
          :class="{ 'tree-item--folder': true }"
          data-folder-id="node.id"
          @click="selectFolder(node.id)"
        >
          <span class="tree-icon">
            <svg viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
              <polygon points="8 5 19 12 8 19"/>
            </svg>
          </span>
          <span class="tree-name">{{ node.name }}</span>
          <div class="tree-actions">
            <button class="icon-btn tree-remove" @click.stop="deleteFolder(node.id)" title="Удалить">
              <svg viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
                <path d="M3 6h18M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2"/>
              </svg>
            </button>
          </div>
        </div>
      </div>
    </div>

    <div class="chat-list">
      <div class="chat-list__header">
        <span class="chat-list__title">Чаты {{ selectedFolderId === 'root' ? '(все)' : '' }}</span>
        <button class="icon-btn tree-create" @click="createChat" title="Новый чат">+</button>
      </div>
      <div class="chat-list__items">
        <div
          v-for="c in chats"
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
        <div v-if="chats.length === 0" class="chat-list__empty">Ничего не найдено</div>
      </div>
    </div>
  </div>
</template>
