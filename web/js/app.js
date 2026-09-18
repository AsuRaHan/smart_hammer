/* =========================================================
   SHam — веб-интерфейс AI-агента
   Протокол сообщений (JSON):
     клиент → сервер: { "type": "chat", "payload": { "text": "..." } }
     сервер → клиент: { "type": "assistant"|"echo"|"error"|"status",
                        "payload": { ... } }
   ========================================================= */

(() => {
'use strict';

// ---------- DOM ----------
const $ = (sel) => document.querySelector(sel);

const app          = $('.app');
const sidebar      = $('#sidebar');
const chatList     = $('#chat-list');
const chatSearch   = $('#chat-search');
const messagesEl   = $('#messages');
const welcomeEl    = $('#welcome');
const inputEl      = $('#input');
const sendBtn      = $('#btn-send');
const connEl       = $('#conn');
const chatTitleEl  = $('#chat-title');

const btnNewChat   = $('#btn-new-chat');
const btnClear     = $('#btn-clear');
const btnExport    = $('#btn-export');
const btnToggle    = $('#btn-toggle-sidebar');
let streamingMsg = null;   // DOM-элемент текущего «живого» пузыря

// ---------- Настройки WS ----------
// Порт WS-сервера — тот, что в config.json (ws.port), по умолчанию 8091.
const WS_PORT = 8091;
const WS_PATH = '/ws';
const WS_URL  = `${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.hostname}:${WS_PORT}${WS_PATH}`;

// =========================================================
// Состояние
// =========================================================
const state = {
    chats: [
        // демо-данные; позже заменим на реальные с сервера
        { id: 'c1', title: 'Планирование задач',   sub: 'сегодня, 14:20' },
        { id: 'c2', title: 'Разбор логов сервера', sub: 'вчера' },
        { id: 'c3', title: 'Идеи для проекта',     sub: '12 мая' },
    ],
    activeChatId: 'c1',
    ws: null,
    reconnectDelay: 1000,
    reconnectTimer: null,
};

// =========================================================
// Утилиты
// =========================================================
const nowTime = () =>
    new Date().toLocaleTimeString('ru-RU', { hour: '2-digit', minute: '2-digit' });

const escapeHtml = (s) =>
    s.replace(/[&<>"']/g, (c) => ({
        '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;',
    }[c]));

const scrollToBottom = () => {
    messagesEl.scrollTop = messagesEl.scrollHeight;
};

// =========================================================
// Рендер сообщений
// =========================================================
function ensureInnerContainer() {
    let inner = messagesEl.querySelector('.messages__inner');
    if (!inner) {
        inner = document.createElement('div');
        inner.className = 'messages__inner';
        messagesEl.appendChild(inner);
    }
    return inner;
}

function hideWelcome() {
    if (welcomeEl && welcomeEl.parentElement) {
        welcomeEl.remove();
    }
}

function appendMessage({ role = 'assistant', text, author, time }) {
    hideWelcome();
    const inner = ensureInnerContainer();

    const el = document.createElement('div');
    el.className = `msg msg--${role}`;

    const avatarChar = role === 'user' ? 'Я' : (role === 'error' ? '!' : 'S');
    const authorName = author ?? (role === 'user' ? 'Вы'
                                : role === 'error' ? 'Ошибка'
                                : 'SHam');

    el.innerHTML = `
        <div class="msg__avatar">${avatarChar}</div>
        <div class="msg__body">
            <div class="msg__head">
                <span class="msg__author"></span>
                <span class="msg__time"></span>
            </div>
            <div class="msg__text"></div>
        </div>
    `;
    el.querySelector('.msg__author').textContent = authorName;
    el.querySelector('.msg__time').textContent   = time ?? nowTime();
    el.querySelector('.msg__text').textContent   = text;

    inner.appendChild(el);
    scrollToBottom();
    return el;
}

// =========================================================
// Отправка
// =========================================================
function sendChat(text) {
    const trimmed = text.trim();
    if (!trimmed) return;

    appendMessage({ role: 'user', text: trimmed });

    if (!state.ws || state.ws.readyState !== WebSocket.OPEN) {
        appendMessage({
            role: 'error',
            text: 'Нет соединения с сервером. Сообщение не отправлено.',
        });
        return;
    }

    const payload = { type: 'chat', payload: { text: trimmed } };
    state.ws.send(JSON.stringify(payload));
}

// =========================================================
// Обработка входящих сообщений
// =========================================================
function handleServerMessage(raw) {
    let msg;
    try {
        msg = JSON.parse(raw);
    } catch {
        // Не JSON — покажем как обычный текст.
        appendMessage({ role: 'assistant', text: raw });
        return;
    }

    const { type, payload } = msg ?? {};

    switch (type) {
        case 'assistant_delta': {
            const chunk = payload?.text ?? '';
            if (!streamingMsg) {
                streamingMsg = appendMessage({ role: 'assistant', text: '' });
                streamingMsg.classList.add('streaming');
            }
            if (chunk) {
                const textEl = streamingMsg.querySelector('.msg__text');
                textEl.textContent += chunk;
            }
            scrollToBottom();
            break;
        }

        case 'assistant':
        case 'chat': {
            const text = payload?.text ?? '';
            if (streamingMsg) {
                // Финализируем живой пузырь.
                streamingMsg.classList.remove('streaming');
                if (text) {
                    streamingMsg.querySelector('.msg__text').textContent = text;
                }
                streamingMsg = null;
            } else {
                appendMessage({ role: 'assistant', text });
            }
            break;
        }

        case 'echo': {
            const inner = payload?.payload ?? payload;
            const text  = inner?.text ?? JSON.stringify(inner);
            appendMessage({ role: 'assistant', text });
            break;
        }

        case 'error': {
            if (streamingMsg) {
                streamingMsg.remove();
                streamingMsg = null;
            }
            appendMessage({
                role: 'error',
                text: payload?.message ?? payload?.text ?? 'Неизвестная ошибка сервера',
            });
            break;
        }

        case 'status':
            console.log('[status]', payload);
            break;

        default:
            console.log('[ws] unhandled message:', msg);
            appendMessage({ role: 'assistant', text: JSON.stringify(msg) });
    }
}

// =========================================================
// WebSocket + авто-реконнект
// =========================================================
function setConn(stateName, text) {
    connEl.classList.remove('online', 'offline', 'connecting');
    connEl.classList.add(stateName);
    connEl.querySelector('.conn__text').textContent = text;
}

function scheduleReconnect() {
    if (state.reconnectTimer) return;
    state.reconnectTimer = setTimeout(() => {
        state.reconnectTimer = null;
        connectWS();
    }, state.reconnectDelay);
    // Экспоненциальный backoff до 15 секунд.
    state.reconnectDelay = Math.min(state.reconnectDelay * 1.7, 15000);
}

function connectWS() {
    setConn('connecting', 'Подключение…');

    let ws;
    try {
        ws = new WebSocket(WS_URL);
    } catch (e) {
        console.error('[ws] construction failed', e);
        setConn('offline', 'Ошибка');
        scheduleReconnect();
        return;
    }
    state.ws = ws;

    ws.onopen = () => {
        state.reconnectDelay = 1000;
        setConn('online', 'Онлайн');
        console.log('[ws] connected', WS_URL);
    };

    ws.onmessage = (ev) => handleServerMessage(ev.data);

    ws.onerror = (ev) => {
        console.warn('[ws] error', ev);
    };

    ws.onclose = () => {
        setConn('offline', 'Отключено');
        console.warn('[ws] closed');
        if (state.ws === ws) state.ws = null;
        scheduleReconnect();
    };
}

// =========================================================
// Сайдбар: чаты
// =========================================================
function renderChatList(filter = '') {
    const q = filter.trim().toLowerCase();
    chatList.innerHTML = '';

    const visible = state.chats.filter(c =>
        !q || c.title.toLowerCase().includes(q) || (c.sub ?? '').toLowerCase().includes(q)
    );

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
        item.dataset.id = c.id;
        item.innerHTML = `
            <svg class="chat-item__icon" viewBox="0 0 24 24" width="16" height="16"
                 fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
                <path d="M21 15a2 2 0 0 1-2 2H7l-4 4V5a2 2 0 0 1 2-2h14a2 2 0 0 1 2 2z"/>
            </svg>
            <div class="chat-item__body">
                <div class="chat-item__title"></div>
                <div class="chat-item__sub"></div>
            </div>
            <button class="chat-item__del" title="Удалить чат" aria-label="Удалить чат">
                <svg viewBox="0 0 24 24" width="14" height="14" fill="none"
                     stroke="currentColor" stroke-width="2" stroke-linecap="round">
                    <path d="M3 6h18M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2"/>
                    <path d="M19 6 18 20a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2L5 6"/>
                </svg>
            </button>
        `;
        item.querySelector('.chat-item__title').textContent = c.title;
        item.querySelector('.chat-item__sub').textContent   = c.sub ?? '';

        // Клик по элементу — выбрать чат.
        item.addEventListener('click', () => selectChat(c.id));

        // Клик по кнопке — удалить (не даём всплыть до выбора чата).
        item.querySelector('.chat-item__del').addEventListener('click', (e) => {
            e.stopPropagation();
            deleteChat(c.id);
        });

        chatList.appendChild(item);
    }
}

function selectChat(id) {
    state.activeChatId = id;
    const c = state.chats.find(x => x.id === id);
    chatTitleEl.textContent = c?.title ?? 'Чат';
    renderChatList(chatSearch.value);
    // Пока без бэкенда — чистим сообщения при переключении.
    clearMessages();
}

function newChat() {
    const id = 'c' + Date.now();
    state.chats.unshift({
        id,
        title: 'Новый чат',
        sub: 'только что',
    });
    selectChat(id);
    inputEl.focus();
}

function deleteChat(id) {
    const c = state.chats.find(x => x.id === id);
    if (!c) return;

    // Подтверждение — чтобы не снести случайно.
    if (!confirm(`Удалить чат «${c.title}»?`)) return;

    // Пока без бэкенда — удаляем только локально.
    // Когда появится API: await fetch(`/api/chats/${id}`, { method: 'DELETE' });
    state.chats = state.chats.filter(x => x.id !== id);

    // Если удалили активный — выбираем первый оставшийся или создаём новый.
    if (state.activeChatId === id) {
        if (state.chats.length > 0) {
            selectChat(state.chats[0].id);
        } else {
            newChat();
        }
    } else {
        renderChatList(chatSearch.value);
    }
}

// =========================================================
// Сообщения: очистка / приветствие
// =========================================================
function clearMessages() {
    messagesEl.innerHTML = '';
    streamingMsg = null;
    // вернём welcome-блок
    const w = document.createElement('div');
    w.className = 'welcome';
    w.id = 'welcome';
    w.innerHTML = `
        <div class="welcome__logo">S</div>
        <h1>Привет, я SHam</h1>
        <p>Ваш AI-агент. Задайте вопрос или начните с подсказки.</p>
        <div class="welcome__chips">
            <button class="chip">Что ты умеешь?</button>
            <button class="chip">Покажи состояние системы</button>
            <button class="chip">Составь план на день</button>
        </div>
    `;
    bindChips(w);
    messagesEl.appendChild(w);
}

function bindChips(root = document) {
    root.querySelectorAll('.chip').forEach((btn) => {
        btn.addEventListener('click', () => {
            inputEl.value = btn.textContent;
            autoResize();
            updateSendState();
            inputEl.focus();
        });
    });
}

// =========================================================
// Composer: авторазмер, состояние кнопки
// =========================================================
function autoResize() {
    inputEl.style.height = 'auto';
    inputEl.style.height = Math.min(inputEl.scrollHeight, 200) + 'px';
}

function updateSendState() {
    const empty = inputEl.value.trim().length === 0;
    sendBtn.disabled = empty || !state.ws || state.ws.readyState !== WebSocket.OPEN;
}

inputEl.addEventListener('input', () => {
    autoResize();
    updateSendState();
});

inputEl.addEventListener('keydown', (e) => {
    if (e.key === 'Enter' && !e.shiftKey) {
        e.preventDefault();
        if (!sendBtn.disabled) {
            sendChat(inputEl.value);
            inputEl.value = '';
            autoResize();
            updateSendState();
        }
    }
});

sendBtn.addEventListener('click', () => {
    if (!sendBtn.disabled) {
        sendChat(inputEl.value);
        inputEl.value = '';
        autoResize();
        updateSendState();
        inputEl.focus();
    }
});

// =========================================================
// Topbar / sidebar
// =========================================================
btnToggle.addEventListener('click', () => {
    // На широком экране — сворачиваем grid, на мобиле — overlay.
    if (window.matchMedia('(max-width: 720px)').matches) {
        app.classList.toggle('sidebar-open');
    } else {
        app.classList.toggle('sidebar-collapsed');
    }
});

btnNewChat.addEventListener('click', newChat);
btnClear.addEventListener('click', clearMessages);

btnExport.addEventListener('click', () => {
    const data = {
        chat: state.activeChatId,
        exportedAt: new Date().toISOString(),
        messages: [...document.querySelectorAll('.msg')].map((el) => ({
            role:   el.classList.contains('msg--user') ? 'user'
                  : el.classList.contains('msg--error') ? 'error'
                  : 'assistant',
            author: el.querySelector('.msg__author')?.textContent ?? '',
            time:   el.querySelector('.msg__time')?.textContent ?? '',
            text:   el.querySelector('.msg__text')?.textContent ?? '',
        })),
    };
    const blob = new Blob([JSON.stringify(data, null, 2)], { type: 'application/json' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = `sham-chat-${Date.now()}.json`;
    a.click();
    URL.revokeObjectURL(a.href);
});

chatSearch.addEventListener('input', () => renderChatList(chatSearch.value));

// =========================================================
// Init
// =========================================================
function init() {
    renderChatList();
    bindChips();
    autoResize();
    updateSendState();
    connectWS();
    inputEl.focus();
}

init();

})();