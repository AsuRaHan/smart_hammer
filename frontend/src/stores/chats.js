/**
 * Store: chats — список чатов, история и «живые» ходы диалога.
 *
 * HTTP (HttpServer.cpp):
 *   GET    /api/chats                         → { chats: ChatSummary[] }
 *   POST   /api/chats { title?, folderId? }   → 201 { id, title }
 *   DELETE /api/chats/:id                     → { ok }
 *   GET    /api/chats/:id/messages?before=&limit= → MessagesPage (пагинация «наверх»)
 * WebSocket (WebSocketServer.cpp):
 *   chat_list, chat_history, assistant_delta, tool_call, tool_result,
 *   tool_approval_request, assistant, error, usage, status
 *
 * Сообщения хранятся по chatId, поэтому стрим не теряется, если переключиться
 * на другой чат, и продолжается «в фоне».
 */
import { computed, reactive, ref } from 'vue';
import { defineStore } from 'pinia';
import { ApiClient } from '../api/client.js';
import { debug } from '../debug.js';
import { useConfigStore } from './config.js';
import {
  userTurn, systemTurn, fromBackendMessages, findStreamingTurn,
  appendDelta, addToolCall, completeToolCall, requestApproval, resolveApproval,
  finalizeTurn, pushError, abortStreaming,
} from '../utils/chatStream.js';

const HISTORY_PAGE = 50;
const ACTIVE_CHAT_KEY = 'sham.activeChat';

const api = new ApiClient();

function byUpdatedDesc(a, b) {
  return String(b.updated_at ?? '').localeCompare(String(a.updated_at ?? ''));
}

export const useChatStore = defineStore('chats', () => {
  const configStore = useConfigStore();

  // --- Состояние ---
  const chats = ref([]);
  const activeChatId = ref(readActiveChat());
  const messagesByChat = reactive({});     // chatId → Turn[]
  const metaByChat = reactive({});         // chatId → { loaded, hasMore, loadingOlder }
  const usageByChat = reactive({});        // chatId → UsageInfo
  const listLoading = ref(false);
  const historyLoading = ref(false);
  const error = ref(null);
  const clientId = ref('');

  let sender = null;          // функция отправки в WebSocket (устанавливается из App)
  let listReloadTimer = null; // debounce для chat_list из WS

  // --- Геттеры ---
  const activeChat = computed(() => chats.value.find((c) => c.id === activeChatId.value) ?? null);
  const activeMessages = computed(() => messagesByChat[activeChatId.value] ?? []);
  const activeMeta = computed(() => metaByChat[activeChatId.value] ?? {});
  const usage = computed(() => usageByChat[activeChatId.value] ?? null);
  const streaming = computed(() => Boolean(findStreamingTurn(activeMessages.value)));
  const anyStreaming = computed(() =>
    Object.values(messagesByChat).some((turns) => Boolean(findStreamingTurn(turns))));

  function readActiveChat() {
    try { return localStorage.getItem(ACTIVE_CHAT_KEY) || null; } catch (_) { return null; }
  }

  function turnsFor(chatId) {
    if (!messagesByChat[chatId]) messagesByChat[chatId] = [];
    return messagesByChat[chatId];
  }

  // --- Список чатов ---
  async function loadChats() {
    listLoading.value = true;
    try {
      const data = await api.get('/chats');
      const list = Array.isArray(data) ? data : (data?.chats ?? []);
      chats.value = [...list].sort(byUpdatedDesc);
      error.value = null;
    } catch (e) {
      error.value = e;
      debug('ChatStore', 'loadChats failed', e?.message);
    } finally {
      listLoading.value = false;
    }
    return chats.value;
  }

  function scheduleListReload() {
    if (listReloadTimer) return;
    listReloadTimer = setTimeout(() => {
      listReloadTimer = null;
      loadChats();
    }, 200);
  }

  async function createChat({ title, folderId } = {}) {
    const data = await api.post('/chats', { title, folderId });
    await loadChats();
    if (data?.id) {
      // Новый чат пустой — историю запрашивать не нужно.
      metaByChat[data.id] = { loaded: true, hasMore: false };
      selectChat(data.id);
    }
    return data?.id ?? null;
  }

  async function deleteChat(id) {
    await api.del('/chats/' + encodeURIComponent(id));
    chats.value = chats.value.filter((c) => c.id !== id);
    delete messagesByChat[id];
    delete metaByChat[id];
    delete usageByChat[id];
    if (activeChatId.value === id) {
      const next = chats.value[0]?.id ?? null;
      selectChat(next);
    }
    return true;
  }

  // --- Выбор чата и история ---
  function selectChat(id) {
    activeChatId.value = id || null;
    try {
      if (id) localStorage.setItem(ACTIVE_CHAT_KEY, id);
      else localStorage.removeItem(ACTIVE_CHAT_KEY);
    } catch (_) { /* приватный режим — не критично */ }
    if (id && !metaByChat[id]?.loaded && !metaByChat[id]?.loading) loadHistory(id);
  }

  /**
   * Загружает историю: последние HISTORY_PAGE сообщений или более старые
   * (older=true — курсор before = ts первого уже показанного сообщения).
   */
  async function loadHistory(id, { older = false } = {}) {
    const meta = (metaByChat[id] = metaByChat[id] ?? { loaded: false, hasMore: false, loadingOlder: false });
    if (older && (meta.loadingOlder || !meta.hasMore)) return;

    const turns = turnsFor(id);
    const before = older ? (turns[0]?.ts || '') : '';

    if (older) meta.loadingOlder = true;
    else { historyLoading.value = true; meta.loading = true; }

    try {
      const data = await api.get(`/chats/${encodeURIComponent(id)}/messages`, { before, limit: HISTORY_PAGE });
      const mapped = fromBackendMessages(data?.messages);
      if (older) {
        // Сервер отдаёт строго старше курсора — дубликатов на стыке не бывает,
        // но на всякий случай отбрасываем уже показанные по ts+role+content.
        const seen = new Set(turns.filter((t) => t.role === 'user').map((t) => `${t.ts}|${t.text}`));
        const fresh = mapped.filter((t) => !(t.role === 'user' && seen.has(`${t.ts}|${t.text}`)));
        messagesByChat[id] = [...fresh, ...turns];
      } else {
        // Если в этом чате прямо сейчас идёт стрим — не теряем живой ход и всё после него.
        const live = findStreamingTurn(turns);
        messagesByChat[id] = live ? [...mapped, ...turns.slice(turns.indexOf(live))] : mapped;
      }
      meta.hasMore = Boolean(data?.has_more);
      meta.loaded = true;
      meta.error = null;
    } catch (e) {
      meta.error = e;
      error.value = e;
      debug('ChatStore', 'loadHistory failed', e?.message);
      if (!older) {
        const turns2 = turnsFor(id);
        if (!turns2.some((t) => t.role === 'system' && t.text?.includes('не удалось'))) {
          turns2.unshift(systemTurn('Не удалось загрузить историю чата. Проверьте соединение с сервером.'));
        }
      }
    } finally {
      meta.loading = false;
      if (older) meta.loadingOlder = false;
      historyLoading.value = false;
    }
  }

  // --- WebSocket ---
  function setSender(fn) { sender = typeof fn === 'function' ? fn : null; }

  function send(payload) {
    if (!sender) return false;
    try {
      return Boolean(sender(payload));
    } catch (e) {
      debug('ChatStore', 'send failed', e?.message);
      return false;
    }
  }

  /** Маршрутизирует входящее событие WebSocket. */
  function handleWsMessage(msg) {
    if (!msg || typeof msg !== 'object') return;
    const type = msg.type;
    const p = msg.payload ?? {};
    debug('ChatStore', 'ws', type, p.chatId ?? '');

    switch (type) {
      case 'status':
        clientId.value = p.clientId ?? '';
        break;

      case 'chat_list':
        // В WS-списке нет folderId и message_count — берём полный список из HTTP.
        scheduleListReload();
        break;

      case 'chat_history': {
        if (!p.chatId) break;
        messagesByChat[p.chatId] = fromBackendMessages(p.messages);
        const meta = (metaByChat[p.chatId] = metaByChat[p.chatId] ?? {});
        meta.loaded = true;
        meta.hasMore = true;
        break;
      }

      case 'assistant_delta':
        if (p.chatId) appendDelta(turnsFor(p.chatId), p);
        break;

      case 'tool_call':
        if (p.chatId) addToolCall(turnsFor(p.chatId), p);
        break;

      case 'tool_result':
        // Этот же тип использует подтверждение переключения инструментов
        // ({ success, action, tools }) — у него нет chatId, пропускаем.
        if (p.chatId && p.callId) completeToolCall(turnsFor(p.chatId), p);
        break;

      case 'tool_approval_request':
        if (p.chatId) requestApproval(turnsFor(p.chatId), p);
        break;

      case 'assistant':
        if (p.chatId) finalizeTurn(turnsFor(p.chatId), { text: p.text ?? '', reasoning: p.reasoning ?? '' });
        break;

      case 'error':
        if (p.chatId) pushError(turnsFor(p.chatId), p.text || p.message || 'Ошибка сервера');
        break;

      case 'usage':
        if (p.chatId) usageByChat[p.chatId] = { n_ctx: p.n_ctx ?? 0, used: p.used ?? 0, pct: p.pct ?? 0, ok: Boolean(p.ok) };
        break;

      case 'tools_list':
      case 'tool_error':
      case 'pong':
      default:
        break;
    }
  }

  /** Соединение потеряно — снимаем «стрим» со всех чатов. */
  function handleWsClose() {
    for (const id of Object.keys(messagesByChat)) abortStreaming(messagesByChat[id]);
  }

  // --- Действия пользователя ---
  /**
   * Отправляет сообщение. Если активного чата нет — создаёт новый.
   * @param {{ text: string, images: { dataUrl: string }[] }} param0
   */
  async function sendMessage({ text = '', images = [] } = {}) {
    const clean = String(text ?? '').trim();
    const imgs = images.map((i) => i.dataUrl).filter(Boolean);
    if (!clean && !imgs.length) return false;

    let chatId = activeChatId.value;
    if (!chatId) chatId = await createChat();
    if (!chatId) {
      error.value = new Error('Не удалось создать чат');
      return false;
    }

    const meta = metaByChat[chatId];
    if (!meta?.loaded && !meta?.loading) await loadHistory(chatId);

    const turns = turnsFor(chatId);
    turns.push(userTurn({ text: clean, images: imgs }));

    const ok = send({ type: 'chat', payload: { chatId, text: clean, images: imgs } });
    if (!ok) pushError(turns, 'Нет соединения с сервером. Сообщение не отправлено.');
    return ok;
  }

  function stopGeneration() {
    const chatId = activeChatId.value;
    if (chatId) send({ type: 'stop', payload: { chatId } });
  }

  /** Ответ на запрос подтверждения инструмента (HITL). */
  function decideApproval(chatId, callId, decision) {
    if (!chatId || !callId) return;
    resolveApproval(turnsFor(chatId), { callId, decision });
    send({ type: 'tool_approval', payload: { chatId, callId, decision } });
  }

  function loadOlder() {
    const id = activeChatId.value;
    if (id) loadHistory(id, { older: true });
  }

  return {
    chats, activeChatId, messagesByChat, metaByChat, usageByChat,
    listLoading, historyLoading, error, clientId,
    activeChat, activeMessages, activeMeta, usage, streaming, anyStreaming,
    loadChats, createChat, deleteChat, selectChat, loadHistory, loadOlder,
    setSender, handleWsMessage, handleWsClose,
    sendMessage, stopGeneration, decideApproval,
  };
});
