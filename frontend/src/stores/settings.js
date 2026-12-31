/**
 * Store: settings — редактор config.json.
 *
 *   GET  /api/config          → весь конфиг
 *   POST /api/config          → merge-patch (проверяет, что верхнеуровневые ключи существуют)
 *   GET  /api/config/reset    → заводские значения
 *   GET  /api/config/export   → скачивание config.json
 *   POST /api/config/import   → заменить переданные ключи целиком
 *
 * Хранит оригинал и черновик; на сервер уходит только diff (utils/configForm.js).
 */
import { computed, reactive, ref, toRaw } from 'vue';
import { defineStore } from 'pinia';
import { ApiClient } from '../api/client.js';
import { debug } from '../debug.js';
import { deepClone, diffConfig, countLeaves, applyMergePatch } from '../utils/configForm.js';

const api = new ApiClient();

export const useSettingsStore = defineStore('settings', () => {
  const original = ref(null);
  const draft = reactive({});
  const loaded = ref(false);
  const loading = ref(false);
  const saving = ref(false);
  const error = ref(null);
  const status = ref('');           // '' | 'saved' | 'reset' | 'imported'

  const patch = computed(() => (loaded.value ? diffConfig(original.value, draft) : {}));
  const changedCount = computed(() => countLeaves(patch.value));
  const dirty = computed(() => changedCount.value > 0);

  function replaceDraft(cfg) {
    for (const k of Object.keys(draft)) delete draft[k];
    Object.assign(draft, deepClone(cfg ?? {}));
  }

  async function load() {
    loading.value = true;
    try {
      original.value = await api.get('/config');
      replaceDraft(original.value);
      error.value = null;
    } catch (e) {
      error.value = e;
      debug('SettingsStore', 'load failed', e?.message);
    } finally {
      loading.value = false;
      loaded.value = true;
    }
  }

  /** Отменить правки: черновик снова равен сохранённому конфигу. */
  function revert() {
    if (original.value) replaceDraft(original.value);
  }

  /** Сохраняет изменения (только diff). После успеха оригинал = черновик. */
  async function save() {
    if (!dirty.value) return true;
    saving.value = true;
    try {
      await api.post('/config', patch.value);
      original.value = deepClone(toRaw(draft));
      // Приводим черновик к сохранённому виду (те же данные, без «мусора»).
      replaceDraft(original.value);
      error.value = null;
      flash('saved');
      return true;
    } catch (e) {
      error.value = e;
      debug('SettingsStore', 'save failed', e?.message);
      throw e;
    } finally {
      saving.value = false;
    }
  }

  /** Сброс к заводским настройкам (бэкенд ApplyDefaults + Save), затем перезагрузка. */
  async function resetToDefaults() {
    await api.get('/config/reset');
    await load();
    flash('reset');
  }

  /** Импорт файла конфигурации: переданные ключи заменяются целиком. */
  async function importText(text) {
    let obj;
    try {
      obj = JSON.parse(text);
    } catch (_) {
      throw new Error('Файл не является корректным JSON');
    }
    if (!obj || typeof obj !== 'object' || Array.isArray(obj)) {
      throw new Error('Ожидается JSON-объект конфигурации');
    }
    await api.post('/config/import', obj);
    await load();
    flash('imported');
  }

  /** Применить merge-patch к черновику (например, из JSON-редактора). */
  function applyPatchToDraft(patchObj) {
    applyMergePatch(draft, deepClone(patchObj));
  }

  function flash(kind) {
    status.value = kind;
    setTimeout(() => { if (status.value === kind) status.value = ''; }, 2500);
  }

  return {
    original, draft, loaded, loading, saving, error, status,
    patch, changedCount, dirty,
    load, revert, save, resetToDefaults, importText, applyPatchToDraft, replaceDraft,
  };
});
