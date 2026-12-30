<script setup>
/**
 * SettingsView — редактор config.json по схеме (utils/settingsSchema.js).
 * Сохраняет только изменённые поля (POST /api/config, merge-patch),
 * поддерживает экспорт, импорт и сброс к заводским.
 */
import { computed, onMounted, ref } from 'vue';
import { useSettingsStore } from '../stores/settings.js';
import { useConfigStore } from '../stores/config.js';
import { SETTINGS_SCHEMA } from '../utils/settingsSchema.js';
import { getPath, setPath, jsonEqual } from '../utils/configForm.js';
import ConfigField from './ConfigField.vue';
import Icon from './Icon.vue';

const store = useSettingsStore();
const configStore = useConfigStore();

const tabs = SETTINGS_SCHEMA;
const activeTabId = ref(tabs[0]?.id ?? 'llm');
const activeTab = computed(() => tabs.find((t) => t.id === activeTabId.value) ?? tabs[0]);

const importInput = ref(null);
const message = ref('');
const messageType = ref('ok');

function show(text, type = 'ok') {
  message.value = text;
  messageType.value = type;
}

onMounted(() => {
  if (!store.loaded) store.load();
});

function valueOf(path) { return getPath(store.draft, path); }
function setValue(path, value) { setPath(store.draft, path, value); }

/** Есть ли правки в полях вкладки (для точки-индикатора). */
function tabHasChanges(tab) {
  if (!store.dirty || !store.original) return false;
  return tab.groups.some((g) => g.fields.some((f) => !jsonEqual(getPath(store.original, f.path), getPath(store.draft, f.path))));
}

async function save() {
  try {
    await store.save();
    await configStore.load();   // app.name/version, llm.vision, адрес WS могли измениться
    show('Сохранено. Настройки модели, портов и логирования применятся после перезапуска SHam.');
  } catch (e) {
    show(e?.message || 'Не удалось сохранить', 'error');
  }
}

function revert() {
  store.revert();
  show('Правки отменены.');
}

async function resetDefaults() {
  if (!window.confirm('Вернуть заводские настройки? Текущий config.json будет перезаписан дефолтами.')) return;
  try {
    await store.resetToDefaults();
    await configStore.load();
    show('Настройки сброшены к заводским.');
  } catch (e) {
    show(e?.message || 'Не удалось сбросить настройки', 'error');
  }
}

function pickImport() { importInput.value?.click(); }

async function onImport(e) {
  const file = e.target.files?.[0];
  e.target.value = '';
  if (!file) return;
  try {
    await store.importText(await file.text());
    await configStore.load();
    show('Конфигурация импортирована.');
  } catch (err) {
    show(err?.message || 'Не удалось импортировать', 'error');
  }
}

const exportUrl = '/api/config/export';
</script>

<template>
  <div class="settings">
    <header class="view-head">
      <div class="view-head__text">
        <h1 class="view-head__title">Настройки</h1>
        <p class="view-head__sub">Правки config.json отправляются на сервер как merge-patch — только изменённые поля.</p>
      </div>
      <div class="view-head__actions">
        <a class="btn btn--ghost btn--sm" :href="exportUrl" download="config.json">
          <Icon name="download" :size="15" /> Экспорт
        </a>
        <button class="btn btn--ghost btn--sm" type="button" @click="pickImport">
          <Icon name="upload" :size="15" /> Импорт
        </button>
        <input ref="importInput" type="file" accept="application/json,.json" hidden @change="onImport" />
        <button class="btn btn--danger-ghost btn--sm" type="button" :disabled="!store.loaded || store.saving" @click="resetDefaults">
          Заводские
        </button>
      </div>
    </header>

    <div v-if="message" class="notice" :class="`notice--${messageType}`" role="status">
      <Icon :name="messageType === 'error' ? 'alert' : 'check'" :size="15" />
      <span>{{ message }}</span>
      <button class="notice__close" type="button" title="Закрыть" @click="message = ''">
        <Icon name="x" :size="14" />
      </button>
    </div>

    <div class="settings__body">
      <nav class="settings__tabs" aria-label="Разделы настроек">
        <button
          v-for="tab in tabs"
          :key="tab.id"
          class="settings__tab"
          :class="{ 'settings__tab--active': tab.id === activeTab.id }"
          type="button"
          @click="activeTabId = tab.id"
        >
          <Icon :name="tab.icon" :size="15" />
          <span>{{ tab.title }}</span>
          <span v-if="tabHasChanges(tab)" class="settings__dot" title="Есть изменения"></span>
        </button>
      </nav>

      <div class="settings__panel">
        <div v-if="store.loading && !store.loaded" class="view-state">
          <span class="spinner"></span> Загрузка конфигурации…
        </div>
        <div v-else-if="store.error && !store.loaded" class="notice notice--error">
          <Icon name="alert" :size="15" />
          <span>Не удалось загрузить конфигурацию: {{ store.error.message }}</span>
          <button class="btn btn--ghost btn--xs" type="button" @click="store.load()">Повторить</button>
        </div>
        <template v-else>
          <section v-for="group in activeTab.groups" :key="group.title" class="settings__group">
            <h2 class="settings__group-title">{{ group.title }}</h2>
            <ConfigField
              v-for="field in group.fields"
              :key="field.path"
              :field="field"
              :model-value="valueOf(field.path)"
              @update:model-value="setValue(field.path, $event)"
            />
          </section>
        </template>
      </div>
    </div>

    <footer class="settings__footer">
      <span class="settings__status" :class="{ 'settings__status--dirty': store.dirty }">
        {{ store.dirty ? `Изменений: ${store.changedCount}` : 'Нет незавершённых правок' }}
      </span>
      <div class="settings__footer-actions">
        <button class="btn btn--ghost btn--sm" type="button" :disabled="!store.dirty || store.saving" @click="revert">Отменить правки</button>
        <button class="btn btn--primary btn--sm" type="button" :disabled="!store.dirty || store.saving" @click="save">
          {{ store.saving ? 'Сохранение…' : 'Сохранить' }}
        </button>
      </div>
    </footer>
  </div>
</template>
