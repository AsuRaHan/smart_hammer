// tools-page.js — standalone-страница управления инструментами (Tool Manager).
//
// Управление инструментами через HTTP (см. WebSocketServer.cpp /api/tools):
//   GET  /api/tools          -> список тулов
//   POST /api/tools/enable   -> включить тулы по именам (body: {tools:[...]})
//   POST /api/tools/disable  -> выключить тулы по именам (body: {tools:[...]})
//
// Сокеты откладываем на будущее — HTTP достаточно для управления.
// Vanilla JS, без jQuery.

import { state, toolsPageMainEl, toolsPageStatusEl } from './store.js';

// --- Состояние ------------------------------------------------------------
let syncTimer = null;

function setStatus(text) {
    if (toolsPageStatusEl) toolsPageStatusEl.textContent = text;
}

// --- Экранирование --------------------------------------------------------
function escapeHtml(str) {
    return String(str == null ? '' : str)
        .replace(/&/g, '&amp;')
        .replace(/</g, '&lt;')
        .replace(/>/g, '&gt;')
        .replace(/"/g, '&quot;')
        .replace(/'/g, '&#39;');
}

// --- Рендер ---------------------------------------------------------------
function render() {
    if (!toolsPageMainEl) return;
    toolsPageMainEl.innerHTML = '';

    if (!state.toolsList.length) {
        const empty = document.createElement('div');
        empty.className = 'tools-empty';
        empty.textContent = 'Инструменты не найдены';
        toolsPageMainEl.appendChild(empty);
        return;
    }

    const wrap = document.createElement('section');
    wrap.className = 'tools-list';

    const head = document.createElement('h2');
    head.className = 'tools-list__title';
    head.textContent = `${state.toolsList.length} инструментов`;
    wrap.appendChild(head);

    for (const t of state.toolsList) {
        wrap.appendChild(renderRow(t));
    }
    toolsPageMainEl.appendChild(wrap);
}

function renderRow(t) {
    const row = document.createElement('div');
    row.className = 'tool-row';

    const label = document.createElement('label');
    label.className = 'tool-row__label';
    label.innerHTML = `
        <div class="tool-row__name">${escapeHtml(t.name)}</div>
        <div class="tool-row__desc">${escapeHtml(t.description || '')}</div>
        <div class="tool-row__kind">${escapeHtml(t.kind || 'local')}</div>
    `;
    row.appendChild(label);

    const input = document.createElement('input');
    input.type = 'checkbox';
    input.className = 'tool-switch__input';
    input.checked = !!t.enabled;
    input.title = t.enabled ? 'Отключить' : 'Включить';
    input.addEventListener('change', () => onToggle(t.name, input));
    row.appendChild(input);

    return row;
}

// --- HTTP -----------------------------------------------------------------
async function onToggle(name, inputEl) {
    const wantEnable = inputEl.checked;
    const action = wantEnable ? 'enable' : 'disable';
    setStatus('⏳ Обновление…');
    try {
        const res = await fetch(`/api/tools/${action}`, {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ tools: [name] }),
        });
        const data = await res.json();
        const ok = data && data.payload && data.payload.success === true;
        if (!ok) {
            inputEl.checked = !wantEnable;
            setStatus('✕ Ошибка: ' + (data?.payload?.error || 'unknown'));
        } else {
            setStatus('✓ Обновлено');
        }
    } catch (e) {
        inputEl.checked = !wantEnable;
        setStatus('✕ Ошибка подключения: ' + e.message);
    }
    scheduleSync();
}

// --- Синхронизация после мутаций -----------------------------------------
function scheduleSync() {
    if (syncTimer) return;
    syncTimer = setTimeout(loadTools, 150);
}

async function loadTools() {
    if (syncTimer) { clearTimeout(syncTimer); syncTimer = null; }
    setStatus('⏳ Загрузка…');
    try {
        const res = await fetch('/api/tools', { method: 'GET' });
        const data = await res.json();
        if (data && Array.isArray(data.payload && data.payload.tools)) {
            state.toolsList = data.payload.tools.map(t => ({
                name: t.name,
                description: t.description || '',
                enabled: !!t.enabled,
                kind: t.kind || 'local',
            }));
            render();
            setStatus('Готово');
        } else {
            setStatus('✕ Пустой ответ');
        }
    } catch (e) {
        setStatus('✕ Ошибка подключения: ' + e.message);
    }
}

// --- Wiring ---------------------------------------------------------------
if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', loadTools);
} else {
    loadTools();
}
