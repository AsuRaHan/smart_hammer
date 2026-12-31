<script setup>
/**
 * MoveChatMenu — меню «Переместить в папку» для строки чата (POST /api/folders/:id/moves).
 */
import { computed, onMounted, onUnmounted, ref } from 'vue';
import { useFoldersStore } from '../stores/folders.js';
import { normalizeFolderId } from '../utils/folderTree.js';
import Icon from './Icon.vue';

const props = defineProps({
  chat: { type: Object, required: true },
});
const emit = defineEmits(['moved']);

const store = useFoldersStore();
const open = ref(false);
const rootEl = ref(null);
const busy = ref(false);

const current = computed(() => normalizeFolderId(props.chat.folderId));
const options = computed(() => [
  { id: store.ROOT_ID, name: 'Корень', depth: 0 },
  ...store.flat.map((f) => ({ id: f.id, name: f.name, depth: f.depth })),
]);

function toggle() { open.value = !open.value; }

function onOutside(e) {
  if (open.value && rootEl.value && !rootEl.value.contains(e.target)) open.value = false;
}
function onKey(e) {
  if (e.key === 'Escape') open.value = false;
}

async function choose(folderId) {
  if (busy.value) return;
  if (folderId === current.value) { open.value = false; return; }
  busy.value = true;
  try {
    const ok = await store.moveChat(props.chat.id, folderId);
    if (ok) emit('moved', folderId);
    open.value = false;
  } finally {
    busy.value = false;
  }
}

onMounted(() => {
  document.addEventListener('mousedown', onOutside);
  document.addEventListener('keydown', onKey);
});
onUnmounted(() => {
  document.removeEventListener('mousedown', onOutside);
  document.removeEventListener('keydown', onKey);
});
</script>

<template>
  <div ref="rootEl" class="move" @click.stop>
    <button class="chat-item__delete move__btn" type="button" title="Переместить в папку" @click="toggle">
      <Icon name="folder" :size="14" />
    </button>

    <div v-if="open" class="move__menu" role="menu">
      <div class="move__title">Переместить в</div>
      <button
        v-for="opt in options"
        :key="opt.id"
        class="move__item"
        :class="{ 'move__item--active': opt.id === current }"
        :style="{ paddingLeft: 10 + opt.depth * 12 + 'px' }"
        type="button"
        role="menuitem"
        :disabled="busy"
        @click="choose(opt.id)"
      >
        <Icon :name="opt.id === store.ROOT_ID ? 'folderOpen' : 'folder'" :size="13" />
        <span>{{ opt.name }}</span>
        <Icon v-if="opt.id === current" name="check" :size="13" class="move__check" />
      </button>
      <div v-if="busy" class="move__hint"><span class="spinner spinner--xs"></span> Перенос…</div>
    </div>
  </div>
</template>
