/**
 * Store: tools.
 *
 * Список инструментов и их состояния.
 */
import { defineStore } from 'pinia';
import { ref } from 'vue';

export const useToolsStore = defineStore('tools', () => {
  const tools = ref([]);
  const enabledTools = ref([]);

  function setTools(list) {
    tools.value = list;
  }

  function setEnabled(list) {
    enabledTools.value = list;
  }

  function toggle(name, enabled) {
    const tool = tools.value.find(t => t.name === name);
    if (!tool) return;
    tool.enabled = enabled;
    if (enabled) {
      if (!enabledTools.value.includes(name)) enabledTools.value.push(name);
    } else {
      enabledTools.value = enabledTools.value.filter(n => n !== name);
    }
  }

  function getTool(name) {
    return tools.value.find(t => t.name === name) ?? null;
  }

  function appendToolCall(p) {
    debug('ToolsStore.appendToolCall', p);
    if (!p || !p.tool_call_id) return;
    const existing = tools.value.find(t => t.name === p.tool_call_id);
    if (existing) {
      existing.last_call = p;
    } else {
      tools.value.push({ name: p.tool_call_id, last_call: p });
    }
  }

  function appendToolResult(p) {
    debug('ToolsStore.appendToolResult', p);
    if (!p || !p.tool_call_id) return;
    const existing = tools.value.find(t => t.name === p.tool_call_id);
    if (existing && existing.last_call) {
      existing.last_call.result = p;
    }
  }

  return { tools, enabledTools, setTools, setEnabled, toggle, getTool };
});
