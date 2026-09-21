// chats.js — список чатов: загрузка, создание, удаление, выбор.
import { state, chatListEl, chatSearchEl, chatTitleEl, inputEl } from './store.js';
import { api, formatSub } from './utils.js';
import { renderMessages, abortAssistantTurn } from './messages.js';
import { updateSendState } from './composer.js';

export function renderChatList(filter = '') {
    const q = filter.trim().toLowerCase();
    chatListEl.innerHTML = '';

    const visible = state.chats.filter(c => !q || c.title.toLowerCase().includes(q));
    if (visible.length === 0) {
        const empty = document.createElement('div');
        empty.style.cssText = 'padding:16px 12px;color:var(--muted-2);font-size:13px;text-align:center';
        empty.textContent = state.chats.length === 0 ? 'Чатов пока нет' : 'Ничего не найдено';
        chatListEl.appendChild(empty);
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
            </button>`;
        item.querySelector('.chat-item__title').textContent = c.title;
        item.querySelector('.chat-item__sub').textContent   = c.sub ?? formatSub(c.updated_at);
        item.addEventListener('click', () => selectChat(c.id));
        item.querySelector('.chat-item__del').addEventListener('click', e => {
            e.stopPropagation();
            deleteChat(c.id);
        });
        chatListEl.appendChild(item);
    }
}

export async function loadChatList() {
    try {
        const data = await api('GET', '/api/chats');
        state.chats = (data.chats ?? []).map(c => ({ ...c, sub: formatSub(c.updated_at) }));
        renderChatList(chatSearchEl.value);
    } catch (e) { console.error('[chats] loadChatList:', e); }
}

export async function selectChat(id) {
    if (!id) return;
    state.activeChatId = id;
    const sum = state.chats.find(c => c.id === id);
    chatTitleEl.textContent = sum?.title ?? 'Чат';
    renderChatList(chatSearchEl.value);

    try {
        const data = await api('GET', `/api/chats/${encodeURIComponent(id)}`);
        if (state.activeChatId !== id) return;
        chatTitleEl.textContent = data.title ?? 'Чат';
        state.activeMessages = data.messages ?? [];
        renderMessages(state.activeMessages);
    } catch (e) {
        console.error('[chats] selectChat:', e);
        renderMessages([]);
    }
    updateSendState();
}

export async function createChat() {
    try {
        const data = await api('POST', '/api/chats', { title: 'Новый чат' });
        await loadChatList();
        await selectChat(data.id);
        inputEl.focus();
    } catch (e) { console.error('[chats] createChat:', e); }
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
            renderChatList(chatSearchEl.value);
        }
    } catch (e) { console.error('[chats] deleteChat:', e); }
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