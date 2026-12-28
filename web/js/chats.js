// chats.js — список чатов: загрузка, создание, удаление, выбор, drag&drop.
import { state, chatListEl, chatSearchEl, chatTitleEl, inputEl } from './store.js';
import * as folderApi from './folderApi.js';
import { api, formatSub } from './utils.js';
import { renderMessages } from './messages.js';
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
        item.dataset.chatId = c.id;
        item.setAttribute('draggable', 'true');
        item.ondragstart = e => onChatDragStart(e, c.id);
        item.ondragover = e => { e.preventDefault(); item.classList.add('drag-over'); };
        item.ondragenter = e => { e.preventDefault(); item.classList.add('drag-over'); };
        item.ondragleave = e => { item.classList.remove('drag-over'); };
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

export async function loadChatList(folderId) {
    try {
        const url = '/api/chats' + (folderId ? `?folderId=${encodeURIComponent(folderId)}` : '');
        const data = await api('GET', url);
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
        const folderId = state.selectedFolderId ?? 'root';
        const data = await api('POST', '/api/chats', { title: 'Новый чат', folderId });
        await loadChatList(folderId);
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

// ---- Drag & drop: чат → папка / чат → чат ----

function onChatDragStart(e, chatId) {
    state.dragChatId = chatId;
    e.dataTransfer.effectAllowed = 'move';
    e.dataTransfer.setData('text/plain', chatId);
    e.dataTransfer.setDragImage(e.target, 0, 0);
    // Снимаем подсветку, пока начинается перетаскивание.
    document.querySelectorAll('.drag-over').forEach(el => el.classList.remove('drag-over'));
}

function resolveTargetFolder(e, chatId) {
    // Если элементомdrop-цели является чат — перемещаем в папку этого чата.
    const hit = e.target.closest && e.target.closest('.chat-item');
    if (hit) {
        const targetChatId = hit.dataset.chatId;
        const target = state.chats.find(c => c.id === targetChatId);
        if (target) return target.folderId || 'root';
    }
    // Иначе используем текущую выбранную папку.
    return state.selectedFolderId ?? 'root';
}

async function onChatDrop(e, chatId) {
    e.preventDefault();
    if (state.dragChatId === null) return;
    const fromId = state.dragChatId;
    state.dragChatId = null;
    if (fromId === chatId) return;

    const targetFolder = resolveTargetFolder(e, chatId);
    try {
        await folderApi.moveChat(fromId, targetFolder);
        await loadChatList(targetFolder);
        if (state.activeChatId === fromId) {
            const moved = state.chats.find(c => c.id === fromId);
            if (moved) await selectChat(moved.id);
        }
    } catch (err) {
        console.error('[chats] moveChatToFolder:', err);
        alert('Не удалось переместить чат в папку');
    }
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