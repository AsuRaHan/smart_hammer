/**
 * Component: ChatTreeNode.
 *
 * Вспомогательный рекурсивный компонент для отображения узла дерева папок.
 */
import { ref, computed } from 'vue';
import { debug } from '../debug.js';
import { useApiClient } from '../composables/useApiClient.js';

/**
 * @typedef {Object} Folder
 * @property {string} id
 * @property {string} name
 * @property {string} [parentId]
 * @property {string} [created_at]
 */

export default {
  name: 'ChatTreeNode',
  props: {
    node: { type: Object, required: true },
    depth: { type: Number, default: 0 },
    rootName: { type: String, default: 'Корень' },
    api: { type: Object, default: null },
  },
  emits: ['folder-select', 'folder-delete'],
  setup(props, { emit }) {
    const api = props.api ?? useApiClient();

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

    async function deleteFolder(id) {
      debug('ChatTreeNode.deleteFolder', 'id=', id);
      try {
        await api.del(`/api/folders/${id}`);
        emit('folder-delete', id);
        debug('ChatTreeNode.deleteFolder', 'ok');
      } catch (e) {
        debug('ChatTreeNode.deleteFolder', 'error', e);
        emit('folder-error', { message: e.message, level: 'error' });
      }
    }

    function selectFolder(id) {
      debug('ChatTreeNode.selectFolder', 'id=', id);
      emit('folder-select', id);
    }

    return {
      hasChildren,
      formatSub,
      selectFolder,
      deleteFolder,
    };
  },
};
</script>

<template>
  <div class="tree-children">
    <div v-for="child in node.children" :key="child.id" class="tree-node">
      <div class="tree-item" :class="{ 'tree-item--folder': hasChildren(child) }" @click="selectFolder(child.id)">
        <span class="tree-icon" :class="hasChildren(child) ? 'tree-icon--expandable' : 'tree-icon--leaf'">
          <svg v-if="hasChildren(child)" viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
            <polygon points="8 5 19 12 8 19"/>
          </svg>
          <span v-else class="tree-icon__dot"></span>
        </span>
        <span class="tree-name">{{ child.name }}</span>
        <div class="tree-actions">
          <button class="icon-btn tree-remove" @click.stop="deleteFolder(child.id)" title="Удалить">
            <svg viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
              <path d="M3 6h18M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2"/>
            </svg>
          </button>
        </div>
      </div>
      <div v-if="hasChildren(child)" class="tree-children">
        <ChatTreeNode :node="child" :depth="depth + 1" :root-name="rootName" />
      </div>
    </div>
  </div>
</template>
