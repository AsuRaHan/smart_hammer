<script setup>
/**
 * WorkingDirectory — рабочая директория агента (GET/POST /api/working-directory).
 * Показывает текущий путь; по клику — поле ввода и кнопка «Перейти».
 */
import { nextTick, ref, watch } from 'vue';
import { useConfigStore } from '../stores/config.js';
import Icon from './Icon.vue';

const configStore = useConfigStore();
const editing = ref(false);
const draft = ref('');
const failed = ref(false);
const inputEl = ref(null);

watch(editing, async (on) => {
  if (on) {
    draft.value = configStore.cwd;
    failed.value = false;
    await nextTick();
    inputEl.value?.focus();
    inputEl.value?.select();
  }
});

async function apply() {
  const path = draft.value.trim();
  if (!path) return;
  const ok = await configStore.setCwd(path);
  if (ok) editing.value = false;
  else failed.value = true;
}

function cancel() {
  editing.value = false;
  failed.value = false;
}
</script>

<template>
  <div class="wd">
    <div class="wd__label">
      <Icon name="folder" :size="14" />
      <span>Рабочая директория</span>
    </div>

    <button v-if="!editing" class="wd__value" type="button" title="Изменить рабочую директорию" @click="editing = true">
      <span class="wd__path">{{ configStore.cwd || 'не задана — нажмите, чтобы указать' }}</span>
    </button>

    <div v-else class="wd__edit">
      <input
        ref="inputEl"
        v-model="draft"
        class="wd__input"
        type="text"
        spellcheck="false"
        autocomplete="off"
        placeholder="Например: C:\work\project или /home/user/project"
        :class="{ 'wd__input--error': failed }"
        @keydown.enter.prevent="apply"
        @keydown.esc.prevent="cancel"
      />
      <div class="wd__actions">
        <button class="btn btn--primary btn--xs" type="button" :disabled="configStore.cwdSaving" @click="apply">
          {{ configStore.cwdSaving ? '…' : 'Перейти' }}
        </button>
        <button class="btn btn--ghost btn--xs" type="button" @click="cancel">Отмена</button>
      </div>
      <div v-if="failed" class="wd__error">Не удалось перейти: проверьте, что папка существует.</div>
    </div>
  </div>
</template>
