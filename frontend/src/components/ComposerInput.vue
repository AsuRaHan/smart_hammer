<script setup>
/**
 * ComposerInput — поле ввода сообщения: текст, прикреплённые изображения
 * (выбор файла, вставка из буфера, drag & drop), кнопки «Отправить» / «Стоп».
 */
import { computed, nextTick, ref } from 'vue';
import { useConfigStore } from '../stores/config.js';
import Icon from './Icon.vue';
import { uid, formatBytes } from '../utils/format.js';

const props = defineProps({
  connected: { type: Boolean, default: false },
  streaming: { type: Boolean, default: false },
});
const emit = defineEmits(['send', 'stop']);

const configStore = useConfigStore();
const text = ref('');
const images = ref([]);          // { id, dataUrl, name, size }
const textarea = ref(null);
const fileInput = ref(null);
const dragging = ref(false);
const tooLarge = ref('');

const MAX_IMAGES = 6;
const MAX_BYTES = 8 * 1024 * 1024;

const canSend = computed(() => props.connected && (text.value.trim().length > 0 || images.value.length > 0));
const placeholder = computed(() => (configStore.vision ? 'Опишите задачу…' : 'Опишите задачу (без изображений — llm.vision=false)…'));

function autoresize() {
  const el = textarea.value;
  if (!el) return;
  el.style.height = 'auto';
  el.style.height = Math.min(el.scrollHeight, 240) + 'px';
}

function onKeydown(e) {
  if (e.key === 'Enter' && !e.shiftKey && !e.isComposing) {
    e.preventDefault();
    submit();
  }
}

function submit() {
  if (!canSend.value) return;
  emit('send', { text: text.value, images: images.value.map((i) => ({ dataUrl: i.dataUrl })) });
  text.value = '';
  images.value = [];
  nextTick(autoresize);
}

function readFile(file) {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(String(reader.result));
    reader.onerror = () => reject(reader.error);
    reader.readAsDataURL(file);
  });
}

async function addFiles(list) {
  tooLarge.value = '';
  for (const file of Array.from(list || [])) {
    if (!file.type.startsWith('image/')) continue;
    if (images.value.length >= MAX_IMAGES) { tooLarge.value = `Не больше ${MAX_IMAGES} изображений.`; break; }
    if (file.size > MAX_BYTES) { tooLarge.value = `${file.name}: файл больше ${formatBytes(MAX_BYTES)}.`; continue; }
    try {
      const dataUrl = await readFile(file);
      images.value.push({ id: uid('img'), dataUrl, name: file.name, size: file.size });
    } catch (_) { /* не удалось прочитать — пропускаем */ }
  }
}

function onPick(e) {
  addFiles(e.target.files);
  e.target.value = '';
}

function onPaste(e) {
  const files = Array.from(e.clipboardData?.files || []).filter((f) => f.type.startsWith('image/'));
  if (files.length) {
    e.preventDefault();
    addFiles(files);
  }
}

function onDrop(e) {
  dragging.value = false;
  addFiles(e.dataTransfer?.files);
}

function removeImage(id) {
  images.value = images.value.filter((i) => i.id !== id);
}

function setText(value) {
  text.value = value || '';
  nextTick(() => { autoresize(); textarea.value?.focus(); });
}

function focus() {
  textarea.value?.focus();
}

defineExpose({ setText, focus, submit });
</script>

<template>
  <footer
    class="composer"
    @dragover.prevent="dragging = true"
    @dragleave.prevent="dragging = false"
    @drop.prevent="onDrop"
  >
    <div class="composer__box" :class="{ 'composer__box--drop': dragging, 'composer__box--busy': streaming }">
      <div v-if="dragging" class="composer__dropzone">Отпустите, чтобы прикрепить изображение</div>

      <div v-if="images.length" class="composer__attachments">
        <div v-for="img in images" :key="img.id" class="attachment">
          <img :src="img.dataUrl" :alt="img.name" />
          <button class="attachment__remove" type="button" title="Убрать" @click="removeImage(img.id)">
            <Icon name="x" :size="12" />
          </button>
        </div>
      </div>

      <textarea
        ref="textarea"
        v-model="text"
        class="composer__input"
        rows="1"
        :placeholder="placeholder"
        @input="autoresize"
        @keydown="onKeydown"
        @paste="onPaste"
      ></textarea>

      <div class="composer__row">
        <button
          class="icon-btn"
          type="button"
          :title="configStore.vision ? 'Прикрепить изображение' : 'Модель без поддержки изображений (llm.vision=false)'"
          :disabled="!configStore.vision"
          @click="fileInput?.click()"
        >
          <Icon name="paperclip" :size="17" />
        </button>
        <input ref="fileInput" type="file" accept="image/*" multiple hidden @change="onPick" />

        <span v-if="tooLarge" class="composer__warn">{{ tooLarge }}</span>
        <span v-else class="composer__hint">Enter — отправить, Shift+Enter — перенос</span>

        <span class="composer__spacer"></span>

        <button v-if="streaming" class="send-btn send-btn--stop" type="button" title="Остановить генерацию" @click="emit('stop')">
          <Icon name="stop" :size="16" />
        </button>
        <button v-else class="send-btn" type="button" :disabled="!canSend" title="Отправить" @click="submit">
          <Icon name="send" :size="16" />
        </button>
      </div>
    </div>
    <div class="composer__note">
      <span>SHam может ошибаться — проверяйте важное.</span>
      <span v-if="!connected" class="composer__note--warn">Нет соединения с сервером.</span>
    </div>
  </footer>
</template>
