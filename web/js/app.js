(() => {
'use strict';

const $ = s => document.querySelector(s);

const app         = $('.app');
const chatList    = $('#chat-list');
const chatSearch  = $('#chat-search');
const messagesEl  = $('#messages');
const inputEl     = $('#input');
const sendBtn     = $('#btn-send');
const connEl      = $('#conn');
const chatTitleEl = $('#chat-title');

const btnNewChat  = $('#btn-new-chat');
const btnClear    = $('#btn-clear');
const btnExport   = $('#btn-export');
const btnToggle   = $('#btn-toggle-sidebar');

const WS_PORT = 8091;
const WS_PATH = '/ws';
const WS_URL  = `${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.hostname}:${WS_PORT}${WS_PATH}`;

const state = {
    chats: [],
    activeChatId: null,
    activeMessages: [],
    streamingMsg: null,
    streamingReasoningEl: null,
    pendingImages: [],   // массив data-URL сжатых картинок, готовых к отправке
    pendingToolCalls: [], // неоконченные блоки tool_call, ждущие tool_result
    ws: null,
    reconnectDelay: 1000,
    reconnectTimer: null,
};

// ---------- utils ----------
const nowTime = () => new Date().toLocaleTimeString('ru-RU', { hour: '2-digit', minute: '2-digit' });
const scrollToBottom = () => { messagesEl.scrollTop = messagesEl.scrollHeight; };

function formatSub(iso) {
    if (!iso) return '';
    const d = new Date(iso);
    if (isNaN(d)) return '';
    const now = new Date();
    if (d.toDateString() === now.toDateString())
        return d.toLocaleTimeString('ru-RU', { hour: '2-digit', minute: '2-digit' });
    return d.toLocaleDateString('ru-RU', { day: '2-digit', month: 'short' });
}

// ---------- API ----------
async function api(method, path, body) {
    const opts = { method, headers: {} };
    if (body !== undefined) {
        opts.headers['Content-Type'] = 'application/json';
        opts.body = JSON.stringify(body);
    }
    const r = await fetch(path, opts);
    if (!r.ok) throw new Error(`${method} ${path} → ${r.status}`);
    const ct = r.headers.get('content-type') ?? '';
    return ct.includes('application/json') ? r.json() : r.text();
}

// ---------- Sidebar ----------
function renderChatList(filter = '') {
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

async function loadChatList() {
    try {
        const data = await api('GET', '/api/chats');
        state.chats = (data.chats ?? []).map(c => ({ ...c, sub: formatSub(c.updated_at) }));
        renderChatList(chatSearch.value);
    } catch (e) { console.error('[api] loadChatList:', e); }
}

// ---------- Messages ----------
function showWelcome() {
    messagesEl.innerHTML = `
        <div class="welcome">
            <div class="welcome__logo">S</div>
            <h1>Привет, я SHam</h1>
            <p>Ваш AI-агент. Задайте вопрос или начните с подсказки.</p>
            <div class="welcome__chips">
                <button class="chip">Что ты умеешь?</button>
                <button class="chip">Покажи состояние системы</button>
                <button class="chip">Составь план на день</button>
            </div>
        </div>
    `;
    bindChips();
}

function ensureInner() {
    let inner = messagesEl.querySelector('.messages__inner');
    if (!inner) {
        inner = document.createElement('div');
        inner.className = 'messages__inner';
        messagesEl.appendChild(inner);
    }
    return inner;
}

function appendMessage({ role, text, images, attachments }) {
    const w = messagesEl.querySelector('.welcome');
    if (w) w.remove();

    const inner = ensureInner();
    const el = document.createElement('div');
    el.className = `msg msg--${role}`;
    const avatarChar = role === 'user' ? 'Я' : role === 'error' ? '!' : 'S';
    const authorName = role === 'user' ? 'Вы' : role === 'error' ? 'Ошибка' : 'SHam';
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
    el.querySelector('.msg__time').textContent   = nowTime();
    // Для image-only сообщения не показываем "заглушку" — показываем картинки.
    const emptyHint = text ?? (role === 'user' && images && images.length ? '' : 'text отсутствует проверь баг');
    el.querySelector('.msg__text').textContent   = emptyHint;
    appendUserImages(images);    // текущие картинки (data-URL)
    appendUserImages(attachments); // картинки из истории (paths /uploads/...)
    inner.appendChild(el);
    scrollToBottom();
    return el;
}

// Лента превью выбранных картинок в composer (из data-URL).
function renderPreviews() {
    const wrap = $('#composer-attachments');
    if (!wrap) return;
    wrap.innerHTML = '';
    state.pendingImages.forEach((url, i) => {
        const box = document.createElement('div');
        box.className = 'attachment';
        box.dataset.index = i;
        const img = document.createElement('img');
        img.alt = 'картинка';
        img.loading = 'lazy';
        img.src = url;
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'attachment__remove';
        btn.title = 'Удалить';
        btn.textContent = '\u00d7';   // символ ×
        btn.addEventListener('click', () => removeImage(i));
        box.appendChild(img);
        box.appendChild(btn);
        wrap.appendChild(box);
    });
    // Показываем/скрываем drag&drop-зону в зависимости от наличия картинок.
    const dz = $('#dropzone');
    if (dz) dz.style.display = state.pendingImages.length ? '' : 'none';
}

// Убирает одну картинку из pendingImages и перерисовывает превью.
function removeImage(index) {
    if (index < 0 || index >= state.pendingImages.length) return;
    state.pendingImages.splice(index, 1);
    console.log(`[images] удалена 1, осталось ${state.pendingImages.length}`);
    renderPreviews();
    updateSendState();
}

// Лог размера изображений, которые сейчас "лежат" в потоке данных (data-URL).
function logImages(label) {
    const b64Chars = state.pendingImages.reduce((a, u) => a + u.length, 0);
    console.log(`[images] ${label}: ${state.pendingImages.length} шт., WS-dанных ${(b64Chars / 1024).toFixed(1)} КБ`);
}

// file → data-URL через FileReader.
function fileToDataUrl(file) {
    return new Promise((resolve, reject) => {
        const r = new FileReader();
        r.onload = () => resolve(r.result);
        r.onerror = reject;
        r.readAsDataURL(file);
    });
}

// Сжимает картинку на клиенте (до maxSide по большей стороне, jpeg quality).
// Делает base64 намного меньше — экономит место в WebSocket-фрейме.
async function compressImage(file, maxSide = 1024, quality = 0.85) {
    const bitmap = await createImageBitmap(file);
    try {
        const scale = Math.min(1, maxSide / Math.max(bitmap.width, bitmap.height));
        const w = Math.round(bitmap.width * scale);
        const h = Math.round(bitmap.height * scale);
        const canvas = document.createElement('canvas');
        canvas.width = w; canvas.height = h;
        const ctx = canvas.getContext('2d');
        ctx.drawImage(bitmap, 0, 0, w, h);
        return canvas.toDataURL('image/jpeg', quality);
    } finally {
        bitmap.close?.();
    }
}

// Приём картинок из FileInput / drag&drop. Хранит уже сжатые data-URL.
async function handleFiles(files) {
    if (!files || files.length === 0) return;
    const MAX_COUNT = 6;
    const LIMIT_PER = 3 * 1024 * 1024;   // 3 МБ на файл (base64 раздувает в 1.33×)

    const urls = [];
    for (const f of files) {
        if (!f || !f.type.startsWith('image/')) continue;
        if (f.size > LIMIT_PER) {
            appendMessage({ role: 'error', text: `«${f.name}» слишком большая (> ${Math.round(LIMIT_PER / 1024)} КБ). Сожмите её.` });
            continue;
        }
        try {
            const url = await compressImage(f, 1024, 0.85);
            if (url) urls.push(url);
        } catch (err) {
            appendMessage({ role: 'error', text: `Не удалось обработать «${f.name}»: ${err?.message || err}` });
        }
        if (urls.length >= MAX_COUNT) break;
    }
    if (urls.length === 0) return;
    state.pendingImages.push(...urls);
    renderPreviews();
    updateSendState();
    logImages(`добавлено ${urls.length} шт.`);
}

// Превью превью (bubble пользователя) с картинками.
function appendUserImages(images) {
    if (!images || images.length === 0) return;
    const inner = ensureInner();
    const wrap = document.createElement('div');
    wrap.className = 'msg__attachments';
    images.forEach((url) => {
        const img = document.createElement('img');
        img.className = 'msg__image';
        img.alt = 'картинка';
        img.loading = 'lazy';
        img.src = url;
        img.addEventListener('click', () => window.open(url, '_blank'));
        wrap.appendChild(img);
    });
    inner.appendChild(wrap);
    scrollToBottom();
}

// Привязка всех трёх способов приёма картинок: file input, paste, drag&drop.
function bindImageHandlers() {
    const fileInput = $('#file-input');
    const dz        = $('#dropzone');
    if (!fileInput) return;

    // 1) Выбор файлов через input (клик по дропзоне открывает диалог).
    fileInput.addEventListener('change', () => {
        handleFiles(fileInput.files);
        fileInput.value = '';   // очищаем, чтобы можно было выбрать тот же файл снова
    });
    dz.addEventListener('click', () => fileInput.click());

    // 2) Drag & drop в зону.
    dz.addEventListener('dragover', e => { e.preventDefault(); dz.classList.add('dragover'); });
    dz.addEventListener('dragleave', () => dz.classList.remove('dragover'));
    dz.addEventListener('drop', e => {
        e.preventDefault();
        dz.classList.remove('dragover');
        if (e.dataTransfer && e.dataTransfer.files.length) handleFiles(e.dataTransfer.files);
    });

    // 3) Paste (Ctrl/Cmd+V) — ловим на document, чтобы работало и вне composer.
    document.addEventListener('paste', async e => {
        const items = e.clipboardData && e.clipboardData.items ? Array.from(e.clipboardData.items) : [];
        if (items.length === 0) return;
        // Есть текстовый item — не блокируем вставку, Ctrl+V работает как обычно.
        for (const item of items) {
            const type = item.type || '';
            if (type.startsWith('text/')) return;
        }
        e.preventDefault();
        const MAX_COUNT = 6, LIMIT_PER = 3 * 1024 * 1024;
        const urls = [];
        for (const item of items) {
            if (!item || !item.type.startsWith('image/')) continue;
            const f = item.getAsFile();
            if (!f || f.size > LIMIT_PER) continue;
            try { const url = await compressImage(f, 1024, 0.85); if (url) urls.push(url); } catch {}
        }
        if (urls.length === 0) return;
        state.pendingImages.push(...urls);
        renderPreviews();
        updateSendState();
        logImages('вставлено из буфера');
    });

    // 4) Fallback: drag&drop прямо в composer (если зона сейчас скрыта).
    window.addEventListener('dragover', e => { e.preventDefault(); });
    window.addEventListener('drop', e => {
        e.preventDefault();
        if (e.dataTransfer && e.dataTransfer.files.length) handleFiles(e.dataTransfer.files);
    });
}

function appendReasoningBlock() {
    const inner = ensureInner();
    const el = document.createElement('div');
    el.className = 'msg msg--reasoning';
    el.innerHTML = `
        <div class="msg__avatar">R</div>
        <div class="msg__body">
            <div class="msg__head">
                <span class="msg__author">Размышления</span>
                <span class="msg__time"></span>
            </div>
            <div class="reasoning__text"></div>
        </div>
    `;
    el.querySelector('.msg__time').textContent = nowTime();
    inner.appendChild(el);
    scrollToBottom();
    return el;
}

// Утилита для экранирования HTML, чтобы логи и символы не ломали верстку
function escapeHTML(str) {
    return str?.replace(/&/g, '&amp;')
                .replace(/</g, '&lt;')
                .replace(/>/g, '&gt;')
                .replace(/"/g, '&quot;')
                .replace(/'/g, '&#039;');
}

// Создаёт предупреждающий баннер, если markdown не удалось отформатировать.
// Так мы гарантируем, что ответ всё равно покажется (хотя бы как текст).
function parseErrorBanner(errorMessage) {
    const banner = document.createElement('div');
    banner.className = 'text-xs text-amber-400 bg-amber-900/30 border border-amber-700 rounded my-2 px-3 py-1.5';
    const msg = (errorMessage || 'markdown').toString().slice(0, 200);
    banner.innerHTML =
        '<span>⚠️ Не удалось отформатировать часть ответа (markdown). Показан текст как есть:</span>' +
        '<span class="text-gray-400">' + escapeHTML(msg) + '</span>';
    return banner.outerHTML;
}

function renderMarkdown(text) {
    if (!text) return '';

    let markdownHtml;
    try {
        // Используем библиотеку marked для генерации HTML
        markdownHtml = marked.parse(text);
    } catch (parseError) {
        // marked упал на каком-то символе (таблица, code fence, спецсимволы и т.д.).
        // Без try/catch это ломало ВЕСЬ рендер сообщения (uncaught exception).
        // Теперь: показываем "сырой" текст (без markdown), но безопасно экранируем HTML,
        // и докладываем пользователю причину через баннер.
        const errText = (parseError?.message || parseError || 'markdown').toString();
        console.error('[renderMarkdown] marked.parse() упал:', errText);
        markdownHtml = parseErrorBanner(errText) + escapeHTML(text);
    }

    const rawHtml = escapeHTML(text); // Сырой (неотформатированный) текст

    // ДВЕ КОЛОНКИ: слева — отформатированный markdown, справа — сырой текст.
    // Так пользователь всегда видит и то, и другое (на мобильных — друг под другом).
    const wrapper = document.createElement('div');
    wrapper.className = 'flex flex-col md:flex-row gap-3 w-full';
    wrapper.innerHTML = `
        <div class="flex-grow min-w-0 markdown-col">${markdownHtml}</div>
        
    `;

    // Добавляем красивую обертку с кнопкой «Копировать» для блоков кода <pre>
    const tempDiv = document.createElement('div');
    tempDiv.innerHTML = wrapper.innerHTML;

    const preBlocks = tempDiv.querySelectorAll('pre');
    preBlocks.forEach((pre, index) => {
        const codeElement = pre.querySelector('code');
        const cleanCode = codeElement ? codeElement.innerText : pre.innerText;

        // Создаем контейнер по вашему CSS-дизайну
        const wrapper = document.createElement('div');
        wrapper.className = 'relative my-3 rounded-lg overflow-hidden border border-gray-700 bg-gray-950 font-mono text-sm';
        
        wrapper.innerHTML = `
            <div class="flex items-center justify-between px-4 py-1.5 bg-gray-900 text-xs text-gray-400 border-b border-gray-800">
                <span>CODE / LOGS</span>
                <button onclick="navigator.clipboard.writeText(this.parentElement.nextElementSibling.innerText); this.textContent='Скопировано!'; setTimeout(()=>this.textContent='Копировать', 2000)" class="hover:text-white transition-colors cursor-pointer">Копировать</button>
            </div>
            <pre class="p-4 overflow-x-auto text-gray-200"><code class="whitespace-pre">${cleanCode}</code></pre>
        `;
        
        pre.parentNode.replaceChild(wrapper, pre);
    });

    return tempDiv.innerHTML;
}
function renderMessages(messages) {
    messagesEl.innerHTML = '';
    state.streamingMsg = null;
    state.streamingReasoningEl = null;
    if (!messages || messages.length === 0) { showWelcome(); return; }
    ensureInner();
    for (const m of messages) {
        appendMessage({
            role: m.role === 'assistant' ? 'assistant' : 'user',
            text: m.content,
            attachments: m.attachments,
        });
    }
}

// ---------- Chat ops ----------
async function selectChat(id) {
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
        renderMessages(state.activeMessages);
    } catch (e) {
        console.error('[api] selectChat:', e);
        renderMessages([]);
    }
    updateSendState();
}

async function createChat() {
    try {
        const data = await api('POST', '/api/chats', { title: 'Новый чат' });
        await loadChatList();
        await selectChat(data.id);
        inputEl.focus();
    } catch (e) { console.error('[api] createChat:', e); }
}

async function deleteChat(id) {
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

// ---------- Send ----------
function sendChat(text) {
    const trimmed = text.trim();
    if (!trimmed || !state.activeChatId) return;

    if (!state.ws || state.ws.readyState !== WebSocket.OPEN) {
        appendMessage({ role: 'error', text: 'Нет соединения с сервером.' });
        return;
    }

    appendMessage({ role: 'user', text: trimmed, images: state.pendingImages });
    state.activeMessages.push({ role: 'user', content: trimmed, images: state.pendingImages });

    // Картинки шлём как data-URL (сохранение на диск и отправка модели — на бэкенде, шаги 2-4).
    logImages('отправлено');
    state.ws.send(JSON.stringify({
        type: 'chat',
        payload: {
            chatId: state.activeChatId,
            text: trimmed,
            images: state.pendingImages,   // массив data-URL
        },
    }));

    // Картинки после отправки уже не нужны — текст переиспользуем, превью очистим.
    state.pendingImages = [];
    renderPreviews();
    autoResize();
    updateSendState();
    inputEl.focus();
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
            renderMessages(state.activeMessages);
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
            state.streamingReasoningEl = appendReasoningBlock();
        }
        if (chunk) {
            state.streamingReasoningEl.querySelector('.reasoning__text').textContent += chunk;
        }
    } else {
        // Пузырь создаём только по ПЕРВОМУ непустому чанку.
        // Раньше пустой «start»-дельта (из AgentSystem::HandleTask) создавал его
        // в самое начало хода — из-за этого финальный ответ оказывался ВЫШЕ
        // tool/reasoning-блоков, и приходилось скроллить вверх.
        if (!state.streamingMsg && chunk.length > 0) {
            state.streamingMsg = appendMessage({ role: 'assistant', text: chunk });
            state.streamingMsg.classList.add('streaming');
        }
        if (chunk) {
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
        state.streamingReasoningEl = null;
    }

    if (state.streamingMsg) {
        state.streamingMsg.classList.remove('streaming');
        if (text) state.streamingMsg.querySelector('.msg__text').textContent = text;
        // Финальный ответ модели — переносим в КОНЕЦ хода в тот же inner-контейнер,
        // где живут все остальные сообщения, чтобы он:
        // 1) стоял ПОСЛЕ tool-вызовов и результатов (а не до них),
        // 2) не "уезжал в сторону" (лежал в .messages__inner, а не в .messages).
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

function appendToolCallBlock(name, args) {
    const w = messagesEl.querySelector('.welcome');
    if (w) w.remove();

    const inner = ensureInner();
    const el = document.createElement('div');
    el.className = 'msg msg--tool-call collapsed';
    el.innerHTML = `
        <div class="msg__avatar">🛠</div>
        <div class="msg__body">
            <div class="msg__head">
                <span class="msg__author">Вызов инструмента</span>
                <span class="msg__time"></span>
            </div>
            <div class="tool__header">
                <button class="tool__toggle" type="button" title="Раскрыть — что, куда и результат">
                    <svg viewBox="0 0 24 24" width="16" height="16" fill="none"
                         stroke="currentColor" stroke-width="2" stroke-linecap="round">
                        <path d="M6 9l6 6 6-6"/>
                    </svg>
                </button>
                <div class="tool__name"></div>
            </div>
            <div class="tool__details is-collapsed">
                <pre class="tool__args"></pre>
                <div class="tool__result"></div>
            </div>
        </div>
    `;
    el.querySelector('.msg__time').textContent = nowTime();
    el.querySelector('.tool__name').textContent = name;
    el.querySelector('.tool__args').textContent = args;
    el.querySelector('.tool__toggle').addEventListener('click', () => {
        el.classList.toggle('collapsed');
        el.classList.toggle('expanded');
        el.querySelector('.tool__details').classList.toggle('is-collapsed');
    });
    inner.appendChild(el);
    scrollToBottom();
    return el;
}

// Встраивает результат внутрь уже созданного блока "Вызов инструмента".
// ВАЖНО: блок НЕ раскрывает — остаётся СВЁРТУТЫМ по умолчанию (виден только
// сам вызов). Подробности (что/куда + результат) показывает пользователь
// по клику на стрелку. Пары tool_call → tool_result подбираются
// последовательно: берётся последний неоткрытый вызов в очереди.
function appendResultInside(callBlock, result) {
    const resultEl = callBlock.querySelector('.tool__result');
    if (!resultEl) return;
    resultEl.textContent = result;
    scrollToBottom();
}

// Фолбэк: если result пришёл без предшествующего tool_call (например,
// после переподключения), показываем отдельным блоком.
function appendToolResultBlock(name, result) {
    const inner = ensureInner();
    const el = document.createElement('div');
    el.className = 'msg msg--tool-result collapsed';
    el.innerHTML = `
        <div class="msg__avatar">📥</div>
        <div class="msg__body">
            <div class="msg__head">
                <span class="msg__author">Результат</span>
                <span class="msg__time"></span>
            </div>
            <div class="tool__header">
                <button class="tool__toggle" type="button" title="Раскрыть подробности">
                    <svg viewBox="0 0 24 24" width="16" height="16" fill="none"
                         stroke="currentColor" stroke-width="2" stroke-linecap="round">
                        <path d="M6 9l6 6 6-6"/>
                    </svg>
                </button>
                <div class="tool__name"></div>
            </div>
            <pre class="tool__result is-collapsed"></pre>
        </div>
    `;
    el.querySelector('.msg__time').textContent = nowTime();
    el.querySelector('.tool__name').textContent = name;
    el.querySelector('.tool__result').textContent = result;
    el.querySelector('.tool__toggle').addEventListener('click', () => {
        el.classList.toggle('collapsed');
        el.classList.toggle('expanded');
        el.querySelector('.tool__result').classList.toggle('is-collapsed');
    });
    inner.appendChild(el);
    scrollToBottom();
    return el;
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
function connectWS() {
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

// ---------- Composer ----------
function autoResize() {
    inputEl.style.height = 'auto';
    inputEl.style.height = Math.min(inputEl.scrollHeight, 200) + 'px';
}
function updateSendState() {
    const hasContent = inputEl.value.trim().length > 0 || state.pendingImages.length > 0;
    sendBtn.disabled = !hasContent
        || !state.ws || state.ws.readyState !== WebSocket.OPEN
        || !state.activeChatId;
}
function submitMessage() {
    if (sendBtn.disabled) return;
    sendChat(inputEl.value);
    inputEl.value = '';
    autoResize();
    updateSendState();
    inputEl.focus();
}
inputEl.addEventListener('input', () => { autoResize(); updateSendState(); });
inputEl.addEventListener('keydown', e => {
    if (e.key === 'Enter' && !e.shiftKey) { e.preventDefault(); submitMessage(); }
});
sendBtn.addEventListener('click', submitMessage);

// ---------- UI ----------
btnToggle.addEventListener('click', () => {
    if (window.matchMedia('(max-width: 720px)').matches) app.classList.toggle('sidebar-open');
    else                                                 app.classList.toggle('sidebar-collapsed');
});
btnNewChat.addEventListener('click', createChat);
btnClear.addEventListener('click', () => { renderMessages([]); });

btnExport.addEventListener('click', () => {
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
});
chatSearch.addEventListener('input', () => renderChatList(chatSearch.value));

function bindChips(root = document) {
    root.querySelectorAll('.chip').forEach(btn => btn.addEventListener('click', () => {
        inputEl.value = btn.textContent;
        autoResize(); updateSendState(); inputEl.focus();
    }));
}

// ---------- Init ----------
async function init() {
    showWelcome();
    bindChips();
    bindImageHandlers();
    autoResize();
    updateSendState();
    renderPreviews();   // спрятать dropzone, если картинки не добавлялись
    connectWS();

    await loadChatList();
    if (state.chats.length === 0) await createChat();
    else                          await selectChat(state.chats[0].id);

    inputEl.focus();
}
init();

})();