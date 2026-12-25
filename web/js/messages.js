// messages.js — рендер сообщений и «живого» хода ассистента.
import { state, messagesEl, btnScrollBottom, usageEl, usageBarEl, usageTextEl } from './store.js';
// import { nowTime, pinToBottom, escapeHTML } from './utils.js';
import { renderMarkdown } from './markdown.js';
import { bindSmoothDetails, expand, collapse } from './smooth-details.js';
import {
    nowTime, pinToBottom, escapeHTML, setSticky, SCROLL_THRESHOLD, isSticky,
} from './utils.js';

// ---------- Публичный API ----------

// Метрика заполнения окна модели (ContextMeter / Usage widget).
// pct — 0..100 (% от n_ctx). ok=false и n_ctx=0 — метрика недоступна
// (прокси режет /v1/tokenize или n_ctx не задан): рисуем индикатор недоступен.
export function renderUsage(n_ctx, used, pct, ok = true) {
    const el = usageEl;
    if (!el) return;

    if (!ok || !n_ctx || !used) {
        el.classList.add('inactive');
        usageTextEl.textContent = '—';
        el.title = 'Заполнение окна модели';
        usageBarEl.style.width = '0%';
        return;
    }

    el.classList.remove('inactive');
    const clamped = Math.max(0, Math.min(100, pct));
    usageBarEl.style.width = clamped + '%';
    // warn/danger — визуальные подсказки, что близок/превысил лимит.
    usageBarEl.classList.toggle('warn', clamped >= 75 && clamped < 100);
    usageBarEl.classList.toggle('danger', clamped >= 100);
    usageTextEl.textContent = `${fmtTokens(used)} / ${fmtTokens(n_ctx)} (${clamped}%)`;
    el.title = `Контекст модели: ${used.toLocaleString('ru-RU')} из ${n_ctx.toLocaleString('ru-RU')} токенов (${clamped}%)`;
}

// Компактное форматирование числа токенов: <1000 — как есть, 1000..999999 — «7.4k»,
// >=1e6 — «1.0M».
function fmtTokens(n) {
    if (n < 1000) return String(n);
    const k = n / 1000;
    if (k < 10) return k.toFixed(1) + 'k';
    if (k < 100) return Math.round(k).toString() + 'k';
    return (k / 100).toFixed(1) + 'M';
}

export function bindAutoScroll() {
    messagesEl.addEventListener('scroll', () => {
        const gap = messagesEl.scrollHeight - messagesEl.scrollTop - messagesEl.clientHeight;
        setSticky(gap < SCROLL_THRESHOLD);
        btnScrollBottom.hidden = isSticky();
    }, { passive: true });

    btnScrollBottom.addEventListener('click', () => {
        setSticky(true);
        btnScrollBottom.hidden = true;
        pinToBottom(null, { force: true });
    });
}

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
        } 
        else if (m.role === 'assistant' && Array.isArray(m.tools) && m.tools.length > 0) {
            // НОВОЕ: Рендерим ассистента вместе с вложенными тулами
            renderToolBlocks(m);
        } 
        else if (m.role === 'tool') {
            // НОВОЕ: Пропускаем отдельные tool-сообщения. 
            // Они уже отрисованы внутри m.tools предыдущего assistant-сообщения.
            continue;
        } 
        else if (m.role === 'reasoning') {
            // Legacy: старые чаты хранили reasoning отдельным сообщением.
            appendReasoningStatic(m.content || '');
        } 
        else {
            // Обычный ответ ассистента без инструментов
            appendAssistantStatic({ text: m.content, reasoning: m.reasoning });
        }
    }
    setSticky(true);
    pinToBottom();
}

// Рисует один пузырь ассистента, внутри которого лежат блоки инструментов.
function renderToolBlocks(m) {
    removeWelcome();
    const el = buildMessageEl('assistant');
    el.querySelector('.msg__text')?.remove();
    const body = el.querySelector('.msg__body');
    const partsEl = document.createElement('div');
    partsEl.className = 'msg__parts';
    body.appendChild(partsEl);

    // 1. Сначала рисуем текст ассистента, если он есть (в т.ч. reasoning)
    if (m.reasoning && m.reasoning.trim()) {
        const rb = createReasoningBlock(partsEl);
        rb.raw = m.reasoning;
        rb.bodyEl.textContent = m.reasoning;
    }

    // 2. Затем рисуем текст ассистента, если он есть
    if (m.content) {
        const cb = createContentBlock(partsEl);
        cb.raw = m.content;
        cb.bodyEl.innerHTML = renderMarkdown(m.content);
    }

    // 2. Затем рисуем блоки инструментов
    for (const t of m.tools) {
        const toolEl = createToolBlock(partsEl, {
            name: t.name,
            args: t.arguments ?? '',
            result: t.result ?? ''
        });
        toolEl.open = true; // В истории раскрываем сразу
        renderToolResult(toolEl, t.result ?? '');
    }

    ensureInner().appendChild(el);
    pinToBottom(el);
}

// Оставляем для совместимости со старыми чатами (если где-то еще вызывается)
function toolMessageFromData(m) {
    // 1. Новый формат бэкенда: плоский объект { role: "tool", content: "<результат>", tool_call_id }
    if (m.role === 'tool') {
        return {
            name:      m.name || 'tool',
            arguments: m.arguments ?? '',
            result:    m.content || '',
            isError:   !!m.isError,
        };
    }
    // 2. Legacy/вложенный формат
    const step = (m.tools && m.tools.length && m.tools[0]) || {};
    return {
        name:      step.name || m.content || 'unknown',
        arguments: step.arguments ?? '',
        result:    step.result ?? '',
        isError:   !!m.isError,
    };
}

export function showWelcome() {
    messagesEl.innerHTML = `
        <div class="welcome">
            <div class="welcome__logo">S</div>
            <h1>Привет, я Smart Hammer</h1>
            <p>Ваш AI-агент. Задайте вопрос или начните с подсказки.</p>
            <div class="welcome__chips">
                <button class="chip">agent.md</button>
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
    pinToBottom(el, { force: true });   // ← «я сам написал — хочу видеть низ»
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
export function appendAssistantStatic({ text, reasoning } = {}) {
    removeWelcome();
    const el = buildMessageEl('assistant');

    // Если есть reasoning — переводим msg на «parts»-модель
    // (как в live-стриме), чтобы reasoning-блок и content-блок
    // жили рядом и одинаково стилизовались.
    if (reasoning) {
        el.querySelector('.msg__text')?.remove();
        const body    = el.querySelector('.msg__body');
        const partsEl = document.createElement('div');
        partsEl.className = 'msg__parts';
        body.appendChild(partsEl);

        const rb = createReasoningBlock(partsEl);
        rb.raw = reasoning;
        rb.bodyEl.textContent = reasoning;

        const cb = createContentBlock(partsEl);
        cb.raw = text || '';
        cb.bodyEl.innerHTML = renderMarkdown(text || '');
    } else {
        const txt = el.querySelector('.msg__text');
        txt.classList.add('markdown');
        txt.innerHTML = renderMarkdown(text || '');
    }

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
    else if (!isError && el.classList.contains('msg__tool--err')) el.classList.remove('msg__tool--err');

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

    // --- Путь 1: стрима не было (реконнект или потеря дельт) ---
    if (!s) {
        const el   = buildMessageEl('assistant');
        const body = el.querySelector('.msg__body');
        el.querySelector('.msg__text')?.remove();

        const partsEl = document.createElement('div');
        partsEl.className = 'msg__parts';
        body.appendChild(partsEl);

        if (reasoning) {
            const rb = createReasoningBlock(partsEl, { collapsed: true });
            rb.raw = reasoning;
            rb.bodyEl.textContent = reasoning;
        }
        if (text) {
            const cb = createContentBlock(partsEl);
            cb.raw = text;
            cb.bodyEl.innerHTML = renderMarkdown(text);
        }

        ensureInner().appendChild(el);
        pinToBottom(el);
        return;
    }

    // --- Путь 2: стрим был — доводим до финала ---
    if (text) {
        const last = lastContentBlock(s.partsEl);
        if (last) {
            last.raw = text;
            last.bodyEl.innerHTML = renderMarkdown(text);
        } else {
            // Стрим был, но контента не пришло — рисуем блок сейчас.
            const cb = createContentBlock(s.partsEl);
            cb.raw = text;
            cb.bodyEl.innerHTML = renderMarkdown(text);
        }
    }

    // Схлопываем все открытые reasoning/tool-блоки.
    s.msgEl.querySelectorAll('details.msg__reasoning, details.msg__tool')
        .forEach(d => collapse(d));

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

function createReasoningBlock(parent, { collapsed = true } = {}) {
    const el = document.createElement('details');
    el.className = 'msg__reasoning';
    el.innerHTML = `
        <summary>
            <svg viewBox="0 0 24 24" width="14" height="14" fill="none"
                 stroke="currentColor" stroke-width="2" stroke-linecap="round">
                <path d="M9 18h6M10 22h4M12 2a7 7 0 0 0-4 12.7V17h8v-2.3A7 7 0 0 0 12 2z"/>
            </svg>
            <span>Размышления</span>
        </summary>
        <div class="details-wrap">
            <div class="details-inner">
                <div class="reasoning__body"></div>
            </div>
        </div>`;
    parent.appendChild(el);
    bindSmoothDetails(el, { collapsed });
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
function createToolBlock(parent, { name, args, collapsed = true }) {
    const el = document.createElement('details');
    el.className = 'msg__tool';
    el.innerHTML = `
        <summary class="msg__tool__head">
            <span class="msg__tool__status"></span>
            <span class="msg__tool__label">Инструмент</span>
            <span class="msg__tool__name"></span>
            <span class="msg__tool__arrow">▾</span>
        </summary>
        <div class="details-wrap">
            <div class="details-inner">
                <div class="msg__tool__body"></div>
            </div>
        </div>`;
    el.querySelector('.msg__tool__name').textContent = name ?? 'unknown';
    const diff = name === 'edit_file' || name === 'subagent:edit_file'
        ? renderEditDiff(args)
        : null;
    if (diff) {
        el.querySelector('.msg__tool__body').appendChild(diff);
    } else {
        el.querySelector('.msg__tool__body').textContent = formatArgs(args);
    }
    parent.appendChild(el);
    bindSmoothDetails(el, { collapsed });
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
    if (!all.length) return null;
    const el = all[all.length - 1];
    // raw нам не важен — мы его всё равно перезапишем; bodyEl достаточно
    return { el, bodyEl: el, raw: '' };
}

function formatArgs(args) {
    if (args == null) return '—';
    if (typeof args === 'string') return args || '—';
    try { return JSON.stringify(args, null, 2); } catch { return String(args); }
}

// Рисует результат инструмента в <div class="msg__tool__result">.
// Для успешного edit_file (результат начинается с "OK:") результат скрываем,
// чтобы не дублировать/перекрывать визуальный diff в теле карточки.
function renderToolResult(toolEl, result) {
    if (result == null) return;
    const trimmed = String(result).trim();
    if (!trimmed) return;
    if (result === 'OK' || trimmed.startsWith('OK:')) return;

    const existing = toolEl.querySelector('.msg__tool__result');
    if (existing) existing.remove();

    const resBox = document.createElement('div');
    resBox.className = 'msg__tool__result';
    resBox.innerHTML = `<div class="msg__tool__result-label">Результат</div>` +
        `<pre class="msg__tool__result-code">${escapeHTML(stringifyResult(result))}</pre>`;
    toolEl.querySelector('.msg__tool__body').appendChild(resBox);
}

function stringifyResult(r) {
    if (r == null) return '—';
    if (typeof r === 'string') return r;
    try { return JSON.stringify(r, null, 2); } catch { return String(r); }
}

// Построчный diff (LCS) для edit_file / subagent:edit_file.
// Принимает args (строку-JSON или объект), пытается извлечь old_string/new_string
// и рисует <div class="msg__tool__diff">. Возвращает null, если diff не применим —
// тогда карточка откатывается к обычному formatArgs(args).
function renderEditDiff(args) {
    let data;
    try {
        data = (typeof args === 'string') ? JSON.parse(args) : args;
    } catch {
        return null;
    }
    if (!data || typeof data !== 'object') return null;
    const oldRaw = data.old_string;
    const newRaw = data.new_string;
    if (typeof oldRaw !== 'string' || typeof newRaw !== 'string') return null;

    const oldLines = (oldRaw.replace(/\r/g, '') || '').split('\n');
    const newLines = (newRaw.replace(/\r/g, '') || '').split('\n');
    if (!oldLines.length && !newLines.length) return null;

    // LCS-таблица (dp[i][j] = длина LCS для suffix'ов oldLines[i..], newLines[j..]).
    const n = oldLines.length, m = newLines.length;
    const dp = Array.from({ length: n + 1 }, () => new Int32Array(m + 1));
    for (let i = n - 1; i >= 0; i--) {
        for (let j = m - 1; j >= 0; j--) {
            dp[i][j] = oldLines[i] === newLines[j]
                ? dp[i + 1][j + 1] + 1
                : Math.max(dp[i + 1][j], dp[i][j + 1]);
        }
    }

    // Проход по таблице: собираем ctx / del / add.
    const rows = [];
    let i = 0, j = 0;
    while (i < n && j < m) {
        if (oldLines[i] === newLines[j]) {
            rows.push({ type: 'ctx', old: oldLines[i], new: newLines[j] });
            i++; j++;
        } else if (dp[i + 1][j] >= dp[i][j + 1]) {
            rows.push({ type: 'del', old: oldLines[i], new: null });
            i++;
        } else {
            rows.push({ type: 'add', old: null, new: newLines[j] });
            j++;
        }
    }
    while (i < n) { rows.push({ type: 'del', old: oldLines[i], new: null }); i++; }
    while (j < m) { rows.push({ type: 'add', old: null, new: newLines[j] }); j++; }

    const addCount  = rows.filter(r => r.type === 'add').length;
    const delCount  = rows.filter(r => r.type === 'del').length;
    const path      = data.path || data.new_path || 'file';

    const wrap = document.createElement('div');
    wrap.className = 'msg__tool__diff';

    const head = document.createElement('div');
    head.className = 'msg__tool__diff-head';
    head.innerHTML =
        `<span class="diff-file">${escapeHTML(path)}</span>` +
        `<span class="diff-counts"><span class="diff-adds">+${addCount}</span>` +
        `<span class="diff-deletes">-${delCount}</span></span>`;
    wrap.appendChild(head);

    const body = document.createElement('div');
    body.className = 'msg__tool__diff-body';
    for (const row of rows) {
        const line = document.createElement('div');
        line.className = `diff-line diff-line--${row.type}`;
        const prefix = row.type === 'del' ? '-' : row.type === 'add' ? '+' : ' ';
        const content = row.old ?? row.new ?? '';
        line.textContent = prefix + content;
        body.appendChild(line);
    }
    wrap.appendChild(body);
    return wrap;
}

// Автоскролл внутри reasoning-блока (у него свой overflow).
function autoScrollReasoning(el) {
    const body = el.querySelector('.reasoning__body');
    if (body) body.scrollTop = body.scrollHeight;
}

// HITL — запрос на подтверждение опасного инструмента. Находит карточку тула
// (в живом ходе — state.streaming.toolEls по callId, иначе создаём её), раскрывает
// её и рисует в теле плашку с 3 кнопками: Разрешить / Разрешить в этом чате /
// Отклонить. По клику отправляет решение на сервер (type=tool_approval), убирает
// плашку и пишет статус.
export function requestToolApproval({ chatId, callId, name, arguments: args }) {
    const s = state.streaming;
    let el = null;
    if (s && s.toolEls && s.toolEls.has(callId)) {
        el = s.toolEls.get(callId);
    }
    if (!el) {
        el = addToolCall({ callId, name, arguments: args });
    }

    // Раскрываем карточку (пока свёрнута в живом ходе).
    expand(el);

    const body = el.querySelector('.msg__tool__body');
    const panel = document.createElement('div');
    panel.className = 'msg__tool__approval';
    panel.innerHTML = `
        <div class="msg__tool__approval-label">Нужно разрешение</div>
        <div class="msg__tool__approval-buttons">
            <button class="msg__tool__approval-btn msg__tool__approval-btn--allow">Разрешить</button>
            <button class="msg__tool__approval-btn msg__tool__approval-btn--session">Разрешить в этом чате</button>
            <button class="msg__tool__approval-btn msg__tool__approval-btn--deny">Отклонить</button>
        </div>`;
    body.appendChild(panel);

    const send = decision => {
        if (!state.ws) return;
        state.ws.send(JSON.stringify({
            type: 'tool_approval',
            payload: { chatId, callId, decision },
        }));
        panel.remove();
        const statusText = decision === 'allow_session' ? 'Разрешено в чате'
                       : decision === 'allow'     ? 'Разрешено'
                       : 'Отклонено';
        const status = document.createElement('div');
        status.className = 'msg__tool__approval-status';
        status.textContent = statusText;
        body.appendChild(status);
    };

    panel.querySelector('.msg__tool__approval-btn--allow').addEventListener('click', () => send('allow'));
    panel.querySelector('.msg__tool__approval-btn--session').addEventListener('click', () => send('allow_session'));
    panel.querySelector('.msg__tool__approval-btn--deny').addEventListener('click', () => send('deny'));
}