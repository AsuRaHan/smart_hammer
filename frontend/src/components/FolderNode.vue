<script setup>
/**
 * FolderNode — узел дерева папок (рекурсивный). Строка: chevron раскрытия,
 * иконка, имя, число чатов, действия (новая вложенная папка, переименование,
 * удаление с подтверждением на месте). Создание/переименование — inline-поля.
 */
import { computed, nextTick, ref } from 'vue';
import { useFoldersStore } from '../stores/folders.js';
import Icon from './Icon.vue';

const props = defineProps({
  folder: { type: Object, required: true },
  depth: { type: Number, default: 0 },
});

const store = useFoldersStore();

const creating = ref(false);
const newName = ref('');
const renaming = ref(false);
const renameDraft = ref('');
const confirming = ref(false);
const createInput = ref(null);
const renameInput = ref(null);
let confirmTimer = null;

const id = computed(() => props.folder.id);
const isRoot = computed(() => id.value === store.ROOT_ID);
const expanded = computed(() => store.isExpanded(id.value));
const selected = computed(() => store.selectedId === id.value);
const loading = computed(() => store.isLoading(id.value));
const count = computed(() => store.counts[id.value] || 0);
const children = computed(() => (props.folder.children || []).map((c) => store.byId[c]).filter(Boolean));

function select() { store.select(id.value); }
function toggle() { store.toggle(id.value); }

async function startCreate() {
  creating.value = true;
  renaming.value = false;
  newName.value = '';
  await nextTick();
  createInput.value?.focus();
}

async function confirmCreate() {
  const name = newName.value.trim();
  if (!name) { creating.value = false; return; }
  await store.create(name, id.value);
  creating.value = false;
}

async function startRename() {
  renaming.value = true;
  renameDraft.value = props.folder.name;
  await nextTick();
  renameInput.value?.focus();
  renameInput.value?.select();
}

async function confirmRename() {
  const name = renameDraft.value.trim();
  if (name && name !== props.folder.name) await store.rename(id.value, name);
  renaming.value = false;
}

function askDelete() {
  if (confirming.value) {
    confirming.value = false;
    store.remove(id.value);
    return;
  }
  confirming.value = true;
  clearTimeout(confirmTimer);
  confirmTimer = setTimeout(() => { confirming.value = false; }, 3000);
}

defineExpose({ startCreate });
</script>

<template>
  <div class="folder-node">
    <div
      class="folder-row"
      :class="{ 'folder-row--active': selected, 'folder-row--root': isRoot }"
      :style="{ paddingLeft: 6 + depth * 12 + 'px' }"
      role="button"
      tabindex="0"
      :title="folder.name"
      @click="select"
      @keydown.enter.prevent="select"
    >
      <button
        class="folder-row__toggle"
        type="button"
        :class="{ 'folder-row__toggle--open': expanded }"
        :title="expanded ? 'Свернуть' : 'Развернуть'"
        @click.stop="toggle"
        @keydown.enter.stop="toggle"
      >
        <Icon name="chevron" :size="13" />
      </button>
      <Icon :name="expanded ? 'folderOpen' : 'folder'" :size="15" class="folder-row__icon" />

      <input
        v-if="renaming"
        ref="renameInput"
        v-model="renameDraft"
        class="folder-row__input"
        type="text"
        maxlength="80"
        @click.stop
        @keydown.enter.stop.prevent="confirmRename"
        @keydown.esc.stop.prevent="renaming = false"
        @blur="confirmRename"
      />
      <span v-else class="folder-row__name">{{ folder.name }}</span>

      <span v-if="count" class="folder-row__count">{{ count }}</span>
      <span v-if="loading" class="spinner spinner--xs folder-row__spinner"></span>

      <span class="folder-row__spacer"></span>
      <span class="folder-row__actions" @click.stop>
        <button class="folder-row__btn" type="button" title="Новая папка" @click="startCreate">
          <Icon name="plus" :size="14" />
        </button>
        <button v-if="!isRoot" class="folder-row__btn" type="button" title="Переименовать" @click="startRename">
          <Icon name="edit" :size="13" />
        </button>
        <button
          v-if="!isRoot"
          class="folder-row__btn"
          type="button"
          :class="{ 'folder-row__btn--confirm': confirming }"
          :title="confirming ? 'Нажмите ещё раз для удаления' : 'Удалить папку'"
          @click="askDelete"
        >
          <Icon :name="confirming ? 'check' : 'trash'" :size="13" />
        </button>
      </span>
    </div>

    <div v-if="creating" class="folder-row folder-row--edit" :style="{ paddingLeft: 6 + (depth + 1) * 12 + 'px' }">
      <input
        ref="createInput"
        v-model="newName"
        class="folder-row__input"
        type="text"
        maxlength="80"
        placeholder="Название папки"
        @keydown.enter.stop.prevent="confirmCreate"
        @keydown.esc.stop.prevent="creating = false"
        @blur="confirmCreate"
      />
    </div>

    <div v-if="expanded && children.length" class="folder-node__children">
      <FolderNode v-for="child in children" :key="child.id" :folder="child" :depth="depth + 1" />
    </div>
  </div>
</template>
