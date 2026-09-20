// messaging.js — данные и логика чатов: CRUD чатов, WebSocket, обработка входящих сообщений.
// Зависит от store (state + узлы), utils (api/formatSub/прокрутка),
// render (отрисовка пузырей/tool-блоков) и composer (updateSendState).
import {
    state, chatList, chatSearch, messagesEl, inputEl, sendBtn, connEl, chatTitleEl,
    btnNewChat, btnClear, btnExport, btnToggle, WS_URL,
} from './store.js';
import { api, formatSub, scrollToBottom } from './utils.js';
import {
    appendMessage, appendReasoningBlock, appendToolCallBlock, appendResultInside,
    appendToolResultBlock, renderMessages, ensureInner, renderMarkdown,
} from './render.js';
import { updateSendState } from './composer.js';

export function renderChatList(filter = '') {
    const q = filter.trim().toLowerCase();
    chatList.innerHTML = '';

    const visible = state.chats.filter(c => !q || c.title.toLowerCase().includes(q));
    if (visible.length === 0) {
        const empty = document.createElement('div');
        empty.style.cssText = 'padding:16px 12px;color:var(--muted-2);font-size:13px;text-align:center';
        empty.textContent = state.chats.length === 0 ? 'Чатов пока нет' : 'Ничего не найдено';
        chatList.appendChild(empty);
        return;
    }

    for (const c of visible) {
        const item = document.createElement('div');
        item.className = 'chat-item' + (c.id === state.activeChatId ? ' active' : '');
        item.innerHTML = `
            <svg class="chat-item__icon" viewBox="0 0 24 24" width="16" height="16"
                 fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
                <path d="M21 15a2 2 0 0 1-2 2H7l-4 4V5a2 2 0 0 1 2-2h14a2 2 0 0 1 2 2z"/>
            </svg>
            <div class="chat-item__body">
                <div class="chat-item__title"></div>
                <div class="chat-item__sub"></div>
            </div>
            <button class="chat-item__del" title="Удалить чат">
                <svg viewBox="0 0 24 24" width="14" height="14" fill="none"
                     stroke="currentColor" stroke-width="2" stroke-linecap="round">
                    <path d="M3 6h18M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2"/>
                    <path d="M19 6 18 20a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2L5 6"/>
                </svg>
            </button>
        `;
        item.querySelector('.chat-item__title').textContent = c.title;
        item.querySelector('.chat-item__sub').textContent = c.sub ?? formatSub(c.updated_at);
        item.addEventListener('click', () => selectChat(c.id));
        item.querySelector('.chat-item__del').addEventListener('click', e => {
            e.stopPropagation();
            deleteChat(c.id);
        });
        chatList.appendChild(item);
    }
}

export async function loadChatList() {
    try {
        const data = await api('GET', '/api/chats');
        state.chats = (data.chats ?? []).map(c => ({ ...c, sub: formatSub(c.updated_at) }));
        renderChatList(chatSearch.value);
    } catch (e) { console.error('[api] loadChatList:', e); }
}

export async function selectChat(id) {
    if (!id) return;
    state.activeChatId = id;
    const sum = state.chats.find(c => c.id === id);
    chatTitleEl.textContent = sum?.title ?? 'Чат';
    renderChatList(chatSearch.value);

    try {
        const data = await api('GET', `/api/chats/${encodeURIComponent(id)}`);
        if (state.activeChatId !== id) return;
        chatTitleEl.textContent = data.title ?? 'Чат';
        state.activeMessages = data.messages ?? [];
        renderMessages(state.activeMessages, { showWelcome: true });
    } catch (e) {
        console.error('[api] selectChat:', e);
        renderMessages([], { showWelcome: true });
    }
    updateSendState();
}

export async function createChat() {
    try {
        const data = await api('POST', '/api/chats', { title: 'Новый чат' });
        await loadChatList();
        await selectChat(data.id);
        inputEl.focus();
    } catch (e) { console.error('[api] createChat:', e); }
}

export async function deleteChat(id) {
    const c = state.chats.find(x => x.id === id);
    if (!c) return;
    if (!confirm(`Удалить чат «${c.title}»?`)) return;

    try {
        await api('DELETE', `/api/chats/${encodeURIComponent(id)}`);
        state.chats = state.chats.filter(x => x.id !== id);

        if (state.activeChatId === id) {
            state.activeChatId = null;
            if (state.chats.length > 0) await selectChat(state.chats[0].id);
            else                        await createChat();
        } else {
            renderChatList(chatSearch.value);
        }
    } catch (e) { console.error('[api] deleteChat:', e); }
}

export function exportChat() {
    const data = {
        chatId: state.activeChatId,
        title: chatTitleEl.textContent,
        exportedAt: new Date().toISOString(),
        messages: state.activeMessages,
    };
    const blob = new Blob([JSON.stringify(data, null, 2)], { type: 'application/json' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = `sham-chat-${state.activeChatId ?? 'unknown'}.json`;
    a.click();
    URL.revokeObjectURL(a.href);
}

// ---------- Incoming WS ----------
function handleServerMessage(raw) {
    let msg;
    try { msg = JSON.parse(raw); }
    catch { appendMessage({ role: 'assistant', text: raw }); return; }

    const { type, payload } = msg ?? {};

    switch (type) {
        case 'chat_list': {
            const chats = payload?.chats ?? [];
            state.chats = chats.map(c => ({ ...c, sub: formatSub(c.updated_at) }));
            const active = state.chats.find(c => c.id === state.activeChatId);
            if (active) chatTitleEl.textContent = active.title;
            renderChatList(chatSearch.value);
            break;
        }
        case 'chat_history':
            if (payload?.chatId !== state.activeChatId) break;
            state.activeMessages = payload.messages ?? [];
            renderMessages(state.activeMessages, { showWelcome: true });
            break;

        case 'tool_call': {
            if (payload?.chatId !== state.activeChatId) break;
            const block = appendToolCallBlock(payload.name, payload.arguments);
            state.pendingToolCalls.push(block);
            break;
        }
        case 'tool_result': {
            if (payload?.chatId !== state.activeChatId) break;
            // Пара tool_result → встраивается внутрь последнего неоткрытого tool_call.
            const target = state.pendingToolCalls.pop();
            if (target) {
                appendResultInside(target, payload.result);
            } else {
                appendToolResultBlock(payload.name, payload.result);
            }
            break;
        }

        case 'assistant_delta': {
            if (payload?.chatId !== state.activeChatId) break;
            const kind  = payload?.kind || 'content';
            const chunk = payload?.text ?? '';

            if (kind === 'reasoning') {
                if (!state.streamingReasoningEl) {
                    state.streamingReasoningEl = appendReasoningBlock({ streaming: true });
                }
                if (chunk) {
                    state.streamingReasoningEl.querySelector('.reasoning__text').textContent += chunk;
                }
            } else {
                // Пузырь создаём только по ПЕРВОМУ непустому чанку.
                if (!state.streamingMsg && chunk.length > 0) {
                    state.streamingMsg = appendMessage({ role: 'assistant', text: chunk, streaming: true });
                    state.streamingMsg.classList.add('streaming');
                }
                if (state.streamingMsg) {
                    state.streamingMsg.querySelector('.msg__text').textContent += chunk;
                }
            }
            scrollToBottom();
            break;
        }

        case 'assistant':
        case 'chat': {
            if (payload?.chatId && payload.chatId !== state.activeChatId) break;
            const text      = payload?.text ?? '';
            const reasoning = payload?.reasoning ?? '';

            if (state.streamingReasoningEl) {
                state.streamingReasoningEl.classList.remove('streaming');
                if (reasoning) {
                    state.streamingReasoningEl.querySelector('.reasoning__text').innerHTML = renderMarkdown(reasoning);
                }
                state.streamingReasoningEl = null;
            }

            if (state.streamingMsg) {
                state.streamingMsg.classList.remove('streaming');
                if (text) {
                    // по завершению стриминга перерисовываем весь ответ как markdown
                    state.streamingMsg.querySelector('.msg__text').innerHTML = renderMarkdown(text);
                }
                const inner = ensureInner();
                inner.appendChild(state.streamingMsg);
                state.streamingMsg = null;
            } else if (text) {
                const finalMsg = appendMessage({ role: 'assistant', text });
                const inner = ensureInner();
                inner.appendChild(finalMsg);
            }

            state.activeMessages.push({ role: 'assistant', content: text, reasoning });
            scrollToBottom();
            break;
        }
        case 'error': {
            if (state.streamingReasoningEl) {
                state.streamingReasoningEl.remove();
                state.streamingReasoningEl = null;
            }
            if (state.streamingMsg) {
                state.streamingMsg.remove();
                state.streamingMsg = null;
            }
            appendMessage({
                role: 'error',
                text: payload?.message ?? payload?.text ?? 'Ошибка сервера'
            });
            break;
        }
        case 'status':
            console.log('[status]', payload);
            break;
        default:
            console.log('[ws] unhandled:', msg);
    }
}

// ---------- WS ----------
function setConn(s, t) {
    connEl.classList.remove('online', 'offline', 'connecting');
    connEl.classList.add(s);
    connEl.querySelector('.conn__text').textContent = t;
}
function scheduleReconnect() {
    if (state.reconnectTimer) return;
    state.reconnectTimer = setTimeout(() => {
        state.reconnectTimer = null;
        connectWS();
    }, state.reconnectDelay);
    state.reconnectDelay = Math.min(state.reconnectDelay * 1.7, 15000);
}
export function connectWS() {
    setConn('connecting', 'Подключение…');
    let ws;
    try { ws = new WebSocket(WS_URL); }
    catch { setConn('offline', 'Ошибка'); scheduleReconnect(); return; }
    state.ws = ws;

    ws.onopen = () => { state.reconnectDelay = 1000; setConn('online', 'Онлайн'); updateSendState(); };
    ws.onmessage = e => handleServerMessage(e.data);
    ws.onerror = e => console.warn('[ws] error', e);
    ws.onclose = () => {
        setConn('offline', 'Отключено');
        if (state.ws === ws) state.ws = null;
        updateSendState();
        scheduleReconnect();
    };
}
