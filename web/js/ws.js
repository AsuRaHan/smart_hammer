// ws.js — WebSocket-клиент и маршрутизация входящих событий.
import {
    state, connEl, WS_URL, chatTitleEl, chatSearchEl,
} from './store.js';
import { formatSub } from './utils.js';
import { renderChatList } from './chats.js';
import {
    renderMessages, appendUserMessage, appendError,
    appendReasoningDelta, appendContentDelta,
    addToolCall, completeToolCall, finalizeAssistantTurn,
    abortAssistantTurn, requestToolApproval,
} from './messages.js';
import { renderUsage } from './messages.js';
import { updateSendState } from './composer.js';

export function log(...args) {
    console.log('[ws]', ...args);
}

function connectWS(onOpen) {
    setConn('connecting', 'Подключение…');
    let ws;
    try { ws = new WebSocket(WS_URL); }
    catch { setConn('offline', 'Ошибка'); scheduleReconnect(); return; }

    state.ws = ws;
    ws.onopen = () => {
        state.reconnectDelay = 1000;
        setConn('online', 'Онлайн');
        updateSendState();
        log('[ws] connected');
        if (onOpen) onOpen();
    };
    ws.onmessage = e => handleServerMessage(e.data);
    ws.onerror   = e => console.warn('[ws] error', e);
    ws.onclose   = () => {
        setConn('offline', 'Отключено');
        if (state.ws === ws) state.ws = null;
        abortAssistantTurn();
        updateSendState();
        scheduleReconnect();
    };
}

export { connectWS, handleServerMessage };

function handleServerMessage(raw) {
    let msg;
    try { msg = JSON.parse(raw); }
    catch { appendError(raw); return; }

    const { type, payload } = msg ?? {};
    const chatId = payload?.chatId;
    // Игнорируем всё, что адресовано не текущему чату.
    if (chatId && chatId !== state.activeChatId) return;

    switch (type) {
        case 'tools_list': {
            state.toolsList = payload?.tools ?? [];
            break;
        }

        case 'chat_list': {
            const chats = payload?.chats ?? [];
            state.chats = chats.map(c => ({ ...c, sub: formatSub(c.updated_at) }));
            const active = state.chats.find(c => c.id === state.activeChatId);
            if (active) chatTitleEl.textContent = active.title;
            renderChatList(chatSearchEl.value);
            break;
        }

        case 'chat_history':
            state.activeMessages = payload?.messages ?? [];
            renderMessages(state.activeMessages);
            break;

        case 'assistant_delta': {
            const chunk = payload?.text ?? '';
            if (!chunk) break;
            if (payload?.kind === 'reasoning') appendReasoningDelta(chunk);
            else                               appendContentDelta(chunk);
            break;
        }

        case 'tool_call':
            addToolCall({
                callId:    payload?.callId,
                name:      payload?.name,
                arguments: payload?.arguments,
            });
            break;

        case 'tool_result':
            completeToolCall({
                callId: payload?.callId,
                result: payload?.result,
                isError: payload?.isError ?? false,
            });
            break;

        case 'tool_approval_request':
            requestToolApproval(payload);
            break;

        case 'usage':
            renderUsage(payload?.n_ctx, payload?.used, payload?.pct, payload?.ok ?? false);
            break;

        case 'assistant': {
            if (state.streaming) {
                if (payload?.kind === 'reasoning' || payload?.kind === 'thinking') appendReasoningDelta(payload?.reasoning ?? '');
                else                                                              appendContentDelta(payload?.text ?? '');
            }
            if (payload?.text) {
                finalizeAssistantTurn({
                    text:      payload.text,
                    reasoning: payload.reasoning ?? '',
                });
            }
            break;
        }

        case 'chat': {
            if (state.streaming) {
                if (payload?.kind === 'reasoning' || payload?.kind === 'thinking') appendReasoningDelta(payload?.reasoning ?? '');
                else                                                              appendContentDelta(payload?.text ?? '');
            }
            if (payload?.text) {
                finalizeAssistantTurn({
                    text:      payload.text,
                    reasoning: payload.reasoning ?? '',
                });
            }
            break;
        }

        case 'error':
            abortAssistantTurn();
            appendError(payload?.message ?? payload?.text ?? 'Ошибка сервера');
            break;

        case 'status':
            // info/ready — можно залогировать, если надо.
            break;

        case 'pong':
            break;

        default:
            // Неизвестные типы просто игнорируем.
    }
}

function setConn(cls, text) {
    if (!connEl) return;
    connEl.classList.remove('online', 'offline', 'connecting');
    connEl.classList.add(cls);
    const tEl = connEl.querySelector('.conn__text');
    if (tEl) tEl.textContent = text;
}

function scheduleReconnect() {
    if (state.reconnectTimer) return;
    state.reconnectTimer = setTimeout(() => {
        state.reconnectTimer = null;
        connectWS();
    }, state.reconnectDelay);
    state.reconnectDelay = Math.min(state.reconnectDelay * 1.7, 15000);
}