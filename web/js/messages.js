// messages.js — рендер сообщений и «живого» хода ассистента.
import { state, messagesEl } from './store.js';
import { nowTime, pinToBottom, escapeHTML } from './utils.js';
import { renderMarkdown } from './markdown.js';

// ---------- Публичный API ----------

// Полная перерисовка истории из массива сообщений.
// Поддерживаем все роли, которые сохраняет бэкенд:
//   user            -> пузыр пользователя;
//   reasoning       -> свёрнутый блок «Размышления»;
//   tool_call       -> пузыр ассистента с блоком инструмента (имя/аргументы/результат);
//   assistant       -> обычный markdown-ответ.
export function renderMessages(messages) {
    messagesEl.innerHTML = '';
    state.streaming = null;

    if (!messages || messages.length === 0) {
        showWelcome();
        return;
    }
    ensureInner();
    for (const m of messages) {
        if (m.role === 'user') {
            appendUserMessage({ text: m.content, images: m.attachments });
        } else if (m.role === 'tool_call' || m.role === 'tool_result') {
            appendToolMessageStatic(toolMessageFromData(m));
        } else if (m.role === 'reasoning') {
            appendReasoningStatic(m.content || '');
        } else {
            appendAssistantStatic({ text: m.content });
        }
    }
    pinToBottom();
}

// Перехватывает tool-сообщение из хранилища: имя/аргументы/результат могут
// лежать либо в m.content (имя), либо в m.tools[].{name,arguments,result}.
function toolMessageFromData(m) {
    const step = (m.tools && m.tools.length && m.tools[0]) || {};
    return {
        name:       m.content || step.name || 'unknown',
        arguments:  step.arguments ?? '',
        result:     step.result ?? '',
        isError:    !!m.isError,
    };
}

export function showWelcome() {
    messagesEl.innerHTML = `
        <div class="welcome">
            <div class="welcome__logo">S</div>
            <h1>Привет, я Smart Hammer</h1>
            <p>Ваш AI-агент. Задайте вопрос или начните с подсказки.</p>
            <div class="welcome__chips">
                <button class="chip">Что ты умеешь?</button>
                <button class="chip">Покажи состояние системы</button>
                <button class="chip">Составь план на день</button>
            </div>
        </div>`;
    bindChips();
}

// Пользовательский пузырь.
export function appendUserMessage({ text, images } = {}) {
    removeWelcome();
    const el   = buildMessageEl('user');
    const body = el.querySelector('.msg__body');

    const txt = el.querySelector('.msg__text');
    if (text) txt.textContent = text;
    else      txt.remove();

    if (images?.length) appendImages(body, images);

    ensureInner().appendChild(el);
    pinToBottom(el);
    return el;
}

// Ошибка в чате.
export function appendError(text) {
    removeWelcome();
    const el = buildMessageEl('error');
    el.querySelector('.msg__text').textContent = text;
    ensureInner().appendChild(el);
    pinToBottom(el);
    return el;
}

// История: assistant-ответ без стрима (markdown-разметка).
export function appendAssistantStatic({ text }) {
    removeWelcome();
    const el   = buildMessageEl('assistant');
    const txt  = el.querySelector('.msg__text');
    txt.classList.add('markdown');
    txt.innerHTML = renderMarkdown(text);
    ensureInner().appendChild(el);
    pinToBottom(el);
    return el;
}

// История: шаге инструмента (tool_call). Рисуем пузыр ассистента с
// свёрнутым блоком: имя инструмента в шапке, а под ним — аргументы и результат.
export function appendToolMessageStatic({ name, arguments: args, result, isError = false } = {}) {
    removeWelcome();
    const el   = buildMessageEl('assistant');
    el.querySelector('.msg__text')?.remove();
    const body = el.querySelector('.msg__body');
    const partsEl = document.createElement('div');
    partsEl.className = 'msg__parts';
    body.appendChild(partsEl);
    // В истории блок раскрываем сразу — чтобы результат инструмента был виден без клика
    // (в живом ходе он свёрнут, и раскрывается по нажатию).
    const toolEl = createToolBlock(partsEl, { name, args, result, isError });
    toolEl.open = true;
    ensureInner().appendChild(el);
    pinToBottom(el);
    return el;
}

// История: размышления агента — свёрнутый блок «Размышления».
export function appendReasoningStatic(reasoning) {
    removeWelcome();
    const el   = buildMessageEl('assistant');
    el.querySelector('.msg__text')?.remove();
    const body = el.querySelector('.msg__body');
    const partsEl = document.createElement('div');
    partsEl.className = 'msg__parts';
    body.appendChild(partsEl);
    const rb = createReasoningBlock(partsEl);
    rb.raw = reasoning;
    rb.bodyEl.textContent = reasoning;
    ensureInner().appendChild(el);
    pinToBottom(el);
}

// ---------- Стриминг «живого» хода ----------

export function beginAssistantTurn() {
    if (state.streaming) return state.streaming;
    removeWelcome();

    const el   = buildMessageEl('assistant');
    el.classList.add('streaming');
    const body = el.querySelector('.msg__body');

    // Убираем placeholder — сегменты будем добавлять сами.
    el.querySelector('.msg__text')?.remove();

    const partsEl = document.createElement('div');
    partsEl.className = 'msg__parts';
    body.appendChild(partsEl);

    ensureInner().appendChild(el);
    pinToBottom(el);

    state.streaming = {
        msgEl: el,
        bodyEl: body,
        partsEl,
        current: null,      // { type, el, bodyEl, raw }
        toolEls: new Map(), // callId → element
    };
    return state.streaming;
}

export function appendReasoningDelta(text) {
    const s = beginAssistantTurn();
    if (s.current?.type !== 'reasoning') {
        s.current = createReasoningBlock(s.partsEl);
    }
    s.current.raw += text;
    s.current.bodyEl.textContent = s.current.raw;
    autoScrollReasoning(s.current.el);
    pinToBottom(s.msgEl);
}

export function appendContentDelta(text) {
    const s = beginAssistantTurn();
    if (s.current?.type !== 'content') {
        s.current = createContentBlock(s.partsEl);
    }
    s.current.raw += text;
    s.current.bodyEl.innerHTML = renderMarkdown(s.current.raw);
    pinToBottom(s.msgEl);
}

export function addToolCall({ callId, name, arguments: args }) {
    const s = beginAssistantTurn();
    // Закрываем текущий открытый блок — следующий дельта откроет новый.
    s.current = null;
    const el = createToolBlock(s.partsEl, { name, args });
    if (callId) s.toolEls.set(callId, el);
    pinToBottom(s.msgEl);
    // Синхронизируем с activeMessages, чтобы renderMessages мог пересобрать ход.
    syncToolMessage({ callId, name, arguments: args, result: '' });
    return el;
}

export function completeToolCall({ callId, result, isError = false }) {
    const s = state.streaming;
    if (!s || !callId) return;
    const el = s.toolEls.get(callId);
    if (!el) return;

    if (isError && !el.classList.contains('msg__tool--err')) el.classList.add('msg__tool--err');

    // Убираем старый результат (если был) и рисуем свежий — вместе с аргументами.
    el.querySelectorAll('.msg__tool__result').forEach(n => n.remove());
    const resBox = document.createElement('div');
    resBox.className = 'msg__tool__result';
    resBox.innerHTML = `<div class="msg__tool__result-label">Результат</div><pre class="msg__tool__result-code">${escapeHTML(stringifyResult(result))}</pre>`;
    el.querySelector('.msg__tool__body').appendChild(resBox);

    // Синхронизируем результат с activeMessages.
    const m = state.activeMessages.find(x => x.role === 'tool_call' && x.tools && x.tools[0] && x.tools[0].callId === callId);
    if (m) m.tools[0].result = result;
    pinToBottom(s.msgEl);
}

// Финальное assistant-сообщение. Если стрима не было (реконнект) — рисуем с нуля.
export function finalizeAssistantTurn({ text, reasoning } = {}) {
    const s = state.streaming;

    if (!s) {
        // Статичная отрисовка полного ответа.
        const el   = buildMessageEl('assistant');
        const body = el.querySelector('.msg__body');
        el.querySelector('.msg__text')?.remove();
        const partsEl = document.createElement('div');
        partsEl.className = 'msg__parts';
        body.appendChild(partsEl);

        if (reasoning) {
            const rb = createReasoningBlock(partsEl);
            rb.raw = reasoning;
            rb.bodyEl.textContent = reasoning;
            rb.el.open = false;      // в истории — свёрнуто
        }
        if (text) {
            const cb = createContentBlock(partsEl);
            cb.raw = text;
            cb.bodyEl.innerHTML = renderMarkdown(text);
        }
        syncReasoning(reasoning);
        ensureInner().appendChild(el);
        pinToBottom(el);
        return;
    }

    // Синхронизируем финальный текст с последним контент-блоком.
    if (text) {
        const last = lastContentBlock(s.partsEl);
        if (last) {
            last.raw = text;
            last.bodyEl.innerHTML = renderMarkdown(text);
        } else if (!hasContentBlock(s.partsEl)) {
            const cb = createContentBlock(s.partsEl);
            cb.raw = text;
            cb.bodyEl.innerHTML = renderMarkdown(text);
        }
    }

    syncReasoning(reasoning);
    s.msgEl.classList.remove('streaming');
    state.streaming = null;
    pinToBottom();
}

// Закрыть «живой» ход без полного текста (например, если пришёл новый user-месседж).
export function abortAssistantTurn() {
    if (!state.streaming) return;
    state.streaming.msgEl.classList.remove('streaming');
    state.streaming = null;
}

// ---------- Внутреннее ----------

function buildMessageEl(role) {
    const el = document.createElement('div');
    el.className = `msg msg--${role}`;
    const avatar = role === 'user' ? 'Я' : role === 'error' ? '!' : 'S';
    const author = role === 'user' ? 'Вы' : role === 'error' ? 'Ошибка' : 'SHam';
    el.innerHTML = `
        <div class="msg__avatar">${avatar}</div>
        <div class="msg__body">
            <div class="msg__head">
                <span class="msg__author">${author}</span>
                <span class="msg__time">${nowTime()}</span>
            </div>
            <div class="msg__text"></div>
        </div>`;
    return el;
}

function createReasoningBlock(parent) {
    const el = document.createElement('details');
    el.className = 'msg__reasoning';
    el.open = false;
    el.innerHTML = `
        <summary>
            <svg viewBox="0 0 24 24" width="14" height="14" fill="none"
                 stroke="currentColor" stroke-width="2" stroke-linecap="round">
                <path d="M9 18h6M10 22h4M12 2a7 7 0 0 0-4 12.7V17h8v-2.3A7 7 0 0 0 12 2z"/>
            </svg>
            <span>Размышления</span>
        </summary>
        <div class="reasoning__body"></div>`;
    parent.appendChild(el);
    return {
        type: 'reasoning',
        el,
        bodyEl: el.querySelector('.reasoning__body'),
        raw: '',
    };
}

function createContentBlock(parent) {
    const el = document.createElement('div');
    el.className = 'msg__content markdown';
    parent.appendChild(el);
    return { type: 'content', el, bodyEl: el, raw: '' };
}

// Блок инструмента: шапка (статус + имя) и тело.
// Тело — это секции «Аргументы» и «Результат» (по отдельности, с экранированием).
// Используется и в живом ходе (addToolCall/completeToolCall), и при статичном
// воспроизведении (appendToolMessageStatic).
function createToolBlock(parent, { name, args, result, isError = false } = {}) {
    const el = document.createElement('details');
    el.className = 'msg__tool' + (isError ? ' msg__tool--err' : ' msg__tool--ok');
    el.open = false;
    el.innerHTML = `
        <summary class="msg__tool__head">
            <span class="msg__tool__status"></span>
            <span class="msg__tool__label">Инструмент</span>
            <span class="msg__tool__name"></span>
            <span class="msg__tool__arrow">▾</span>
        </summary>
        <div class="msg__tool__body"></div>`;
    el.querySelector('.msg__tool__name').textContent = name ?? 'unknown';

    const body = el.querySelector('.msg__tool__body');
    if (args != null && args !== '') {
        const argsBox = document.createElement('div');
        argsBox.className = 'msg__tool__args';
        argsBox.innerHTML = `<div class="msg__tool__args-label">Аргументы</div><pre class="msg__tool__args-code">${escapeHTML(formatArgs(args))}</pre>`;
        body.appendChild(argsBox);
    }
    if (result != null && result !== '') {
        const resBox = document.createElement('div');
        resBox.className = 'msg__tool__result';
        resBox.innerHTML = `<div class="msg__tool__result-label">Результат</div><pre class="msg__tool__result-code">${escapeHTML(stringifyResult(result))}</pre>`;
        body.appendChild(resBox);
    }
    parent.appendChild(el);
    return el;
}

// Синхронизация шага инструмента с state.activeMessages, чтобы renderMessages
// (в т.ч. во время живого хода) мог пересобрать ленту целиком.
function syncToolMessage({ callId, name, arguments: args, result }) {
    const existing = state.activeMessages.find(x =>
        x.role === 'tool_call' && x.tools && x.tools[0] && x.tools[0].callId === callId);
    if (existing) {
        existing.content = name;
        existing.tools[0].name = name;
        existing.tools[0].arguments = args;
        existing.tools[0].result = result;
    } else {
        state.activeMessages.push({
            role: 'tool_call', content: name,
            tools: [{ callId, name, arguments: args, result }],
        });
    }
}

function syncReasoning(reasoning) {
    if (!reasoning) return;
    if (!state.activeMessages.some(x => x.role === 'reasoning')) {
        state.activeMessages.push({ role: 'reasoning', content: reasoning });
    }
}

function appendImages(parent, images) {
    const wrap = document.createElement('div');
    wrap.className = 'msg__attachments';
    for (const url of images) {
        const img = document.createElement('img');
        img.className = 'msg__image';
        img.alt = 'картинка';
        img.loading = 'lazy';
        img.src = url;
        img.addEventListener('click', () => window.open(url, '_blank'));
        wrap.appendChild(img);
    }
    parent.appendChild(wrap);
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

function removeWelcome() {
    messagesEl.querySelector('.welcome')?.remove();
}

function bindChips() {
    messagesEl.querySelectorAll('.welcome .chip').forEach(btn => {
        btn.addEventListener('click', () => {
            const evt = new CustomEvent('chip:pick', { detail: btn.textContent, bubbles: true });
            btn.dispatchEvent(evt);
        });
    });
}

function hasContentBlock(parent) {
    return !!parent.querySelector('.msg__content');
}
function lastContentBlock(parent) {
    const all = parent.querySelectorAll('.msg__content');
    return all.length ? { bodyEl: all[all.length - 1] } : null;
}

function formatArgs(args) {
    if (args == null) return '—';
    if (typeof args === 'string') return args || '—';
    try { return JSON.stringify(args, null, 2); } catch { return String(args); }
}

function stringifyResult(r) {
    if (r == null) return '—';
    if (typeof r === 'string') return r;
    try { return JSON.stringify(r, null, 2); } catch { return String(r); }
}

// Автоскролл внутри reasoning-блока (у него свой overflow).
function autoScrollReasoning(el) {
    const body = el.querySelector('.reasoning__body');
    if (body) body.scrollTop = body.scrollHeight;
}