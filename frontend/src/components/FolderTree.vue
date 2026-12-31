<script setup>
/**
 * FolderTree — блок дерева папок в сайдбаре: «Все чаты», корень и вложенные папки.
 * Дети подгружаются лениво при первом раскрытии узла.
 */
import { computed, onMounted, ref } from 'vue';
import { useFoldersStore } from '../stores/folders.js';
import Icon from './Icon.vue';
import FolderNode from './FolderNode.vue';

const store = useFoldersStore();
const rootNode = ref(null);

const total = computed(() => store.counts.all || 0);
const allSelected = computed(() => store.selectedId === store.ALL_ID);

onMounted(() => {
  store.loadChildren(store.ROOT_ID);
});
</script>

<template>
  <div class="folder-tree">
    <div class="folder-tree__head">
      <span class="folder-tree__title">Папки</span>
      <button class="icon-btn folder-tree__add" type="button" title="Новая папка в корне" @click="rootNode?.startCreate()">
        <Icon name="plus" :size="15" />
      </button>
    </div>

    <div
      class="folder-row folder-row--all"
      :class="{ 'folder-row--active': allSelected }"
      role="button"
      tabindex="0"
      @click="store.select(store.ALL_ID)"
      @keydown.enter.prevent="store.select(store.ALL_ID)"
    >
      <Icon name="chat" :size="15" class="folder-row__icon" />
      <span class="folder-row__name">Все чаты</span>
      <span class="folder-row__count">{{ total }}</span>
    </div>

    <FolderNode ref="rootNode" :folder="store.byId[store.ROOT_ID]" :depth="0" />
  </div>
</template>
