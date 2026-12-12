// settings-page.js — standalone-страница настроек Smart Hammer.
//
// Data-oriented архитектура, повторяющая web/js/settings.js:
// SCHEMA = массив секций {title, section, fields[]},
// field = {key, label, type, min, max, step, options, placeholder, default, note}.
//
// Типы: 'text', 'password', 'number', 'range', 'select', 'checkbox', 'array', 'readonly'.

import { api } from './utils.js';
import { settingsPageMainEl, settingsPageStatusEl } from './store.js';

// --- SCHEMA ---------------------------------------------------------------
// Покрывает все секции config.json.
const SCHEMA = [
    {
        title: 'Приложение',
        section: 'app',
        fields: [
            { key: 'version', label: 'Версия', type: 'readonly' },
            { key: 'name', label: 'Имя приложения', type: 'text' },
        ],
    },
    {
        title: 'Ядро',
        section: 'core',
        fields: [
            { key: 'web_search_api_key', label: 'API-ключ web search', type: 'password' },
        ],
    },
    {
        title: 'HTTP',
        section: 'http',
        fields: [
            { key: 'enabled', label: 'Включить HTTP-сервер', type: 'checkbox' },
            { key: 'host', label: 'Host', type: 'text' },
            { key: 'port', label: 'Port', type: 'number', min: 1, max: 65535, step: 1 },
        ],
    },
    {
        title: 'LLM',
        section: 'llm',
        fields: [
            { key: 'enabled', label: 'Включить LLM', type: 'checkbox' },
            { key: 'api_key', label: 'API-ключ', type: 'password' },
            { key: 'base_url', label: 'Base URL', type: 'text' },
            { key: 'model', label: 'Модель', type: 'text' },
            { key: 'backend', label: 'Backend', type: 'text' },
            { key: 'auth_header', label: 'Auth header', type: 'text' },
            { key: 'auth_prefix', label: 'Auth prefix', type: 'text' },
            { key: 'frequency_penalty', label: 'Frequency penalty', type: 'number', min: -2, max: 2, step: 0.01 },
            { key: 'loop_detector_enabled', label: 'Loop detector', type: 'checkbox' },
            { key: 'max_reasoning_chars', label: 'Max reasoning chars', type: 'number', min: 0, max: 100000, step: 1 },
            { key: 'max_tokens', label: 'Max tokens', type: 'number', min: 0, max: 100000, step: 1 },
            { key: 'max_tool_iterations', label: 'Max tool iterations', type: 'number', min: 0, max: 100, step: 1 },
            { key: 'min_p', label: 'Min p', type: 'number', min: 0, max: 1, step: 0.01 },
            { key: 'presence_penalty', label: 'Presence penalty', type: 'number', min: -2, max: 2, step: 0.01 },
            { key: 'recent_tool_results_full', label: 'Recent tool results full', type: 'number', min: 0, max: 100, step: 1 },
            { key: 'repeat_last_n', label: 'Repeat last n', type: 'number', min: 0, max: 100, step: 1 },
            { key: 'repeat_penalty', label: 'Repeat penalty', type: 'number', min: 0, max: 2, step: 0.01 },
            { key: 'safety_margin', label: 'Safety margin', type: 'number', min: 0, max: 1, step: 0.01 },
            { key: 'seed', label: 'Seed', type: 'number', min: 0, max: 1000000000, step: 1 },
            { key: 'system_prompt', label: 'System prompt', type: 'text' },
            { key: 'temperature', label: 'Temperature', type: 'number', min: 0, max: 2, step: 0.01 },
            { key: 'timeout_sec', label: 'Timeout sec', type: 'number', min: 1, max: 3600, step: 1 },
            { key: 'top_k', label: 'Top k', type: 'number', min: 0, max: 100, step: 1 },
            { key: 'top_p', label: 'Top p', type: 'number', min: 0, max: 1, step: 0.01 },
            { key: 'vision', label: 'Vision', type: 'checkbox' },
        ],
    },
    {
        title: 'Логирование',
        section: 'log',
        fields: [
            { key: 'level', label: 'Уровень', type: 'select', options: ['trace', 'debug', 'info', 'warn', 'error', 'critical'] },
            { key: 'file', label: 'Файл', type: 'text' },
        ],
    },
    {
        title: 'MCP',
        section: 'mcp',
        fields: [
            { key: 'enabled', label: 'Включить MCP', type: 'checkbox' },
            { key: 'servers', label: 'Серверы', type: 'array' },
        ],
    },
    {
        title: 'Память',
        section: 'memory',
        fields: [
            { key: 'enabled', label: 'Включить память', type: 'checkbox' },
            { key: 'compact_min_records', label: 'Compact min records', type: 'number', min: 0, max: 100000, step: 1 },
            { key: 'compact_ratio', label: 'Compact ratio', type: 'number', min: 0, max: 1, step: 0.01 },
            { key: 'default_category', label: 'Default category', type: 'text' },
            { key: 'dir', label: 'Dir', type: 'text' },
            { key: 'max_memory_bytes', label: 'Max memory bytes', type: 'number', min: 0, max: 10000000000, step: 1 },
            { key: 'recall_k', label: 'Recall k', type: 'number', min: 0, max: 100, step: 1 },
            {
                title: 'Embedder',
                section: 'memory.embedder',
                fields: [
                    { key: 'api_key', label: 'API-ключ', type: 'password' },
                    { key: 'base_url', label: 'Base URL', type: 'text' },
                    { key: 'mode', label: 'Mode', type: 'text' },
                    { key: 'model', label: 'Model', type: 'text' },
                    { key: 'timeout_sec', label: 'Timeout sec', type: 'number', min: 1, max: 3600, step: 1 },
                ],
            },
            {
                title: 'HNSW',
                section: 'memory.hnsw',
                fields: [
                    { key: 'M', label: 'M', type: 'number', min: 1, max: 100, step: 1 },
                    { key: 'ef_construction', label: 'ef_construction', type: 'number', min: 1, max: 1000, step: 1 },
                    { key: 'ef_search', label: 'ef_search', type: 'number', min: 1, max: 1000, step: 1 },
                ],
            },
            {
                title: 'Hybrid',
                section: 'memory.hybrid',
                fields: [
                    { key: 'enabled', label: 'Включить hybrid', type: 'checkbox' },
                    { key: 'keyword_weight', label: 'Keyword weight', type: 'number', min: 0, max: 1, step: 0.01 },
                ],
            },
        ],
    },
    {
        title: 'RAG',
        section: 'rag',
        fields: [
            { key: 'enabled', label: 'Включить RAG', type: 'checkbox' },
            {
                title: 'Index',
                section: 'rag.index',
                fields: [
                    {
                        title: 'Chunking',
                        section: 'rag.index.chunking',
                        fields: [
                            { key: 'chunk_overlap', label: 'chunk_overlap', type: 'number', min: 0, max: 10000, step: 1 },
                            { key: 'chunk_size', label: 'chunk_size', type: 'number', min: 100, max: 100000, step: 1 },
                            { key: 'min_chunk_size', label: 'min_chunk_size', type: 'number', min: 1, max: 100000, step: 1 },
                        ],
                    },
                    { key: 'dir', label: 'Dir', type: 'text' },
                    {
                        title: 'HNSW',
                        section: 'rag.index.hnsw',
                        fields: [
                            { key: 'M', label: 'M', type: 'number', min: 1, max: 100, step: 1 },
                            { key: 'ef_construction', label: 'ef_construction', type: 'number', min: 1, max: 1000, step: 1 },
                            { key: 'ef_search', label: 'ef_search', type: 'number', min: 1, max: 1000, step: 1 },
                        ],
                    },
                    {
                        title: 'Hybrid',
                        section: 'rag.index.hybrid',
                        fields: [
                            { key: 'enabled', label: 'Включить hybrid', type: 'checkbox' },
                            { key: 'keyword_weight', label: 'Keyword weight', type: 'number', min: 0, max: 1, step: 0.01 },
                        ],
                    },
                    { key: 'incremental', label: 'Incremental', type: 'checkbox' },
                    { key: 'top_k', label: 'Top k', type: 'number', min: 0, max: 100, step: 1 },
                    {
                        title: 'Sources',
                        section: 'rag.index.sources',
                        fields: [
                            { key: 'exclude_globs', label: 'exclude_globs', type: 'array' },
                            { key: 'include_ext', label: 'include_ext', type: 'array' },
                            { key: 'include_globs', label: 'include_globs', type: 'array' },
                            { key: 'max_file_bytes', label: 'max_file_bytes', type: 'number', min: 0, max: 1000000000, step: 1 },
                        ],
                    },
                ],
            },
        ],
    },
    {
        title: 'Realtime',
        section: 'realtime',
        fields: [
            { key: 'max_frame_ms', label: 'Max frame ms', type: 'number', min: 0, max: 10000, step: 1 },
            { key: 'tick_hz', label: 'Tick hz', type: 'number', min: 0, max: 1000, step: 1 },
        ],
    },
    {
        title: 'Хранилище',
        section: 'storage',
        fields: [
            { key: 'chats_dir', label: 'Chats dir', type: 'text' },
        ],
    },
    {
        title: 'Инструменты',
        section: 'tools',
        fields: [
            { key: 'default_enabled', label: 'default_enabled', type: 'array' },
            { key: 'disabled', label: 'disabled', type: 'array' },
        ],
    },
    {
        title: 'WebSocket',
        section: 'ws',
        fields: [
            { key: 'enabled', label: 'Включить WebSocket', type: 'checkbox' },
            { key: 'host', label: 'Host', type: 'text' },
            { key: 'port', label: 'Port', type: 'number', min: 1, max: 65535, step: 1 },
            { key: 'path', label: 'Path', type: 'text' },
        ],
    },
];

// --- DOM-рефы -------------------------------------------------------------
const mainEl = settingsPageMainEl;
const statusEl = settingsPageStatusEl;

// --- readFieldValue -------------------------------------------------------
function readFieldValue(field, inp) {
    const type = field.type;
    if (type === 'readonly') return null;

    if (type === 'checkbox') {
        return inp.checked ? true : '';
    }

    if (type === 'array') {
        // Массив строк — из <input list> / textarea или списка строк.
        if (inp.tagName === 'TEXTAREA') {
            return inp.value.split('\n').map(s => s.trim()).filter(Boolean);
        }
        const list = inp.dataset?.value;
        if (list) return list.split('\n').map(s => s.trim()).filter(Boolean);
        return [];
    }

    if (type === 'number') {
        return Number(inp.value);
    }

    // text, password, select
    return inp.value;
}

// --- applyValue -----------------------------------------------------------
function applyValue(field, inp, value) {
    const type = field.type;

    if (type === 'readonly') return;

    if (type === 'checkbox') {
        inp.checked = !!value;
        return;
    }

    if (type === 'array') {
        if (inp.tagName === 'TEXTAREA') {
            inp.value = (value || []).join('\n');
            return;
        }
        const list = inp.dataset?.options;
        if (list) {
            inp.dataset.value = (value || []).join('\n');
        }
        return;
    }

    if (type === 'number') {
        inp.value = value === '' || value == null ? '' : String(value);
        return;
    }

    // text, password, select
    inp.value = value === '' || value == null ? '' : String(value);
}

// --- renderRow ------------------------------------------------------------
function renderRow(section, field, values) {
    const row = document.createElement('div');
    row.className = 'settings-row';

    const label = document.createElement('label');
    label.className = 'settings-row__label';
    label.textContent = field.label;

    const control = document.createElement('div');
    control.className = 'settings-row__control';

    if (field.type === 'readonly') {
        const val = values?.[section.section]?.[field.key];
        const span = document.createElement('span');
        span.className = 'settings-readonly';
        span.textContent = val ?? '';
        control.appendChild(span);
    } else if (field.type === 'array') {
        // Массив строк — список строк с кнопками «Добавить» / «Удалить».
        const list = document.createElement('div');
        list.className = 'settings-array';

        const textarea = document.createElement('textarea');
        textarea.className = 'settings-input';
        textarea.dataset.field = field.key;
        textarea.dataset.section = section.section;
        if (field.placeholder) textarea.placeholder = field.placeholder;
        list.appendChild(textarea);

        const addBtn = document.createElement('button');
        addBtn.type = 'button';
        addBtn.className = 'settings-array__add';
        addBtn.textContent = 'Добавить';
        addBtn.addEventListener('click', () => {
            const arr = (textarea.value.split('\n').map(s => s.trim()).filter(Boolean));
            arr.push('');
            textarea.value = arr.join('\n');
        });
        list.appendChild(addBtn);

        const removeBtn = document.createElement('button');
        removeBtn.type = 'button';
        removeBtn.className = 'settings-array__remove';
        removeBtn.textContent = 'Удалить';
        removeBtn.addEventListener('click', () => {
            const arr = textarea.value.split('\n').map(s => s.trim()).filter(Boolean);
            if (arr.length > 0) arr.pop();
            textarea.value = arr.join('\n');
        });
        list.appendChild(removeBtn);

        control.appendChild(list);
    } else {
        const inp = document.createElement('input');
        inp.type = field.type;
        inp.className = 'settings-input';
        inp.dataset.field = section.section + '.' + field.key;
        inp.dataset.section = section.section;
        if (field.placeholder) inp.placeholder = field.placeholder;
        if (field.type === 'checkbox') {
            inp.className = 'settings-input settings-checkbox';
        }
        control.appendChild(inp);
    }

    row.appendChild(label);
    row.appendChild(control);
    return row;
}

// --- renderSection --------------------------------------------------------
function renderSection(section, values) {
    const wrap = document.createElement('section');
    wrap.className = 'settings-section';

    const title = document.createElement('h2');
    title.className = 'settings-section__title';
    title.textContent = section.title;
    wrap.appendChild(title);

    for (const field of section.fields) {
        wrap.appendChild(renderRow(section, field, values));
    }
    return wrap;
}

// --- renderBody -----------------------------------------------------------
function renderBody(values) {
    if (!mainEl) return;
    mainEl.innerHTML = '';   // очищаем перед рендером, чтобы не дублировать секции
    for (const section of SCHEMA) mainEl.appendChild(renderSection(section, values));
}

// --- Состояние ------------------------------------------------------------
let _configValues = {};
let _wd = '';   // последнее полное состояние конфига из /api/config

// Загружает конфиг с бэкенда (/api/config) и рисует форму.
async function loadConfig() {
    try {
        const data = await api('GET', '/api/config');   // api() уже проверяет r.ok
        if (data && typeof data === 'object') _configValues = data;
    } catch (_) {
        // API недоступен при тестировании фронтенда в браузере — показываем дефолты из SCHEMA.
    }
    renderBody(_configValues);
}

// Загружает текущий working directory (/api/working-directory).
async function loadWorkingDir() {
    try {
        const data = await api('GET', '/api/working-directory');
        if (data && typeof data === 'object' && data.cwd) _wd = data.cwd;
    } catch (_) {
        _wd = '';
    }
}

// Собирает «свёрнутый» конфиг: для обычных секций — {section: {key: value}};
// для array — {section: {key: [строки]}}; readonly не включается.
function collectChanges() {
    const changes = {};
    for (const section of SCHEMA) {
        if (!section.section) continue;
        const inputs = mainEl.querySelectorAll(
            `.settings-input[data-field^="${section.section}."]`);
        if (inputs.length === 0) continue;

        const payload = {};
        for (const inp of inputs) {
            const dot = inp.dataset.field.indexOf('.');
            const fieldKey = dot >= 0 ? inp.dataset.field.slice(dot + 1) : inp.dataset.field;
            const field = section.fields.find(f => f.key === fieldKey);
            if (!field) continue;

            const value = readFieldValue(field, inp);
            if (value !== '' && value !== null && value !== undefined) {
                payload[fieldKey] = value;
            }
        }
        if (Object.keys(payload).length > 0) changes[section.section] = payload;
    }
    return Object.keys(changes).length ? changes : null;
}

// Сохраняет изменения на бэкенд. При успехе перезагружает конфиг и WD,
// показывает статус «✓ Сохранено» с fade-анимацией.
async function saveConfig() {
    const body = collectChanges();
    if (!body) return;

    try {
        await api('POST', '/api/config', body);
        _configValues = {};
        await loadConfig();
        await loadWorkingDir();

        statusEl.textContent = '✓ Сохранено';
        statusEl.classList.add('saved');
        setTimeout(() => statusEl.classList.remove('saved'), 1500);
    } catch (e) {
        statusEl.textContent = '✕ Ошибка: ' + e.message;
    }
}

// --- Управление окном -----------------------------------------------------
function openSettingsPage() {
    const page = document.querySelector('.settings-page');
    const body = document.querySelector('.settings-page-body');
    if (!page) return;
    page.classList.add('open');
    if (body) body.style.overflow = 'hidden';
    // Блокируем скролл body.
    document.body.style.overflow = 'hidden';
}

function closeSettingsPage() {
    const page = document.querySelector('.settings-page');
    const body = document.querySelector('.settings-page-body');
    if (!page) return;
    page.classList.remove('open');
    if (body) body.style.overflow = '';
    document.body.style.overflow = '';
}

// --- Wiring ---------------------------------------------------------------
loadConfig();
loadWorkingDir();

// При загрузке: если `.settings-page` в DOM — сразу openSettingsPage() + renderBody.
if (document.querySelector('.settings-page')) {
    renderBody(_configValues);
    openSettingsPage();
}
