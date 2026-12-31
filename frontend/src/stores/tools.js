/**
 * Store: tools — список инструментов агента и их включение/выключение.
 *
 *   GET  /api/tools                      → { ok, payload: { tools: [{name, description, enabled, kind}] } }
 *   POST /api/tools/enable  {tools:[..]} → { ok, payload: { success, action, tools: [изменённые] } }
 *   POST /api/tools/disable {tools:[..]}
 *
 * Бэкенд при переключении сам сохраняет tools.default_enabled в config.json
 * (только локальные инструменты; kind === 'mcp' управляется MCP-сервером).
 */
import { computed, ref } from 'vue';
import { defineStore } from 'pinia';
import { ApiClient } from '../api/client.js';
import { debug } from '../debug.js';

const api = new ApiClient();

function normalize(list) {
  return (Array.isArray(list) ? list : []).map((t) => ({
    name: String(t?.name ?? ''),
    description: String(t?.description ?? ''),
    enabled: Boolean(t?.enabled),
    kind: t?.kind === 'mcp' ? 'mcp' : 'local',
  }));
}

export const useToolsStore = defineStore('tools', () => {
  const tools = ref([]);
  const loading = ref(false);
  const saving = ref(false);
  const error = ref(null);

  const local = computed(() => tools.value.filter((t) => t.kind === 'local'));
  const mcp = computed(() => tools.value.filter((t) => t.kind === 'mcp'));
  const enabledCount = computed(() => tools.value.filter((t) => t.enabled).length);

  async function load() {
    loading.value = true;
    try {
      const data = await api.get('/tools');
      tools.value = normalize(data?.payload?.tools);
      error.value = null;
    } catch (e) {
      error.value = e;
      debug('ToolsStore', 'load failed', e?.message);
    } finally {
      loading.value = false;
    }
    return tools.value;
  }

  /**
   * Включает или выключает инструменты по именам.
   * @returns {boolean} успех
   */
  async function setEnabled(names, enabled) {
    const list = (Array.isArray(names) ? names : [names]).filter(Boolean);
    if (!list.length) return true;
    saving.value = true;
    try {
      const data = await api.post(`/tools/${enabled ? 'enable' : 'disable'}`, { tools: list });
      const ok = Boolean(data?.payload?.success);
      if (ok) {
        // Бэкенд возвращает список реально изменённых имён.
        const changed = new Set(data?.payload?.tools ?? list);
        for (const t of tools.value) {
          if (changed.has(t.name)) t.enabled = Boolean(enabled);
        }
      }
      return ok;
    } catch (e) {
      error.value = e;
      debug('ToolsStore', 'setEnabled failed', e?.message);
      return false;
    } finally {
      saving.value = false;
    }
  }

  async function setAllLocal(enabled) {
    const names = local.value.filter((t) => t.enabled !== enabled).map((t) => t.name);
    return setEnabled(names, enabled);
  }

  return { tools, loading, saving, error, local, mcp, enabledCount, load, setEnabled, setAllLocal };
});
