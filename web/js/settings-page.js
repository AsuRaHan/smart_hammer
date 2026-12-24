// settings-page.js — standalone-страница настроек Smart Hammer.
//
// Data-oriented архитектура, повторяющая web/js/settings.js:
// SCHEMA = массив секций {title, section, fields[]},
// field = {key, label, type, min, max, step, options, placeholder, default, note, title, section, nested}.
//
// Типы: 'text', 'password', 'number', 'range', 'select', 'checkbox', 'array', 'readonly'.
// Поля с флагом `nested: true` рисуются как вложенные подформы (структурированные поля,
// а не textarea). Поля с `type: 'array'` рисуются как редактор строк (добавить/удалить строки).

import { api } from './utils.js';
import { settingsPageMainEl, settingsPageStatusEl } from './store.js';
import { syncVisionUI, isVisionEnabled } from './composer.js';

// --- SCHEMA ---------------------------------------------------------------
// Покрывает все секции config.json. Вложенные секции (memory.embedder, memory.hnsw,
// memory.hybrid, rag.index и т.п.) рисуются как отдельные подформы.
const SCHEMA = [
    {
        title: 'Приложение',
        section: 'app',
        fields: [
            { key: 'version', label: 'Версия', type: 'readonly' },
            { key: 'name', label: 'Имя приложения', type: 'text' },
            { key: 'working_directory', label: 'Working directory', type: 'text', title: 'Рабочая директория (относительно папки программы).' },
        ],
    },
    {
        title: 'Ядро',
        section: 'core',
        fields: [
            { key: 'web_search_api_key', label: 'API-ключ web search', type: 'password', title: 'Ключ для поиска в интернете (если используется).' },
        ],
    },
    {
        title: 'HTTP',
        section: 'http',
        fields: [
            { key: 'enabled', label: 'Включить HTTP-сервер', type: 'checkbox', title: 'Включает веб-интерфейс и API.' },
            { key: 'host', label: 'Host', type: 'text', title: 'Адрес, на котором слушать сервер (например 0.0.0.0).' },
            { key: 'port', label: 'Port', type: 'number', min: 1, max: 65535, step: 1, title: 'Портовый номер (1–65535).' },
            { key: 'root', label: 'Root', type: 'text', title: 'Папка, на которой слушать HTTP-сервер (например web).' },
        ],
    },
    {
        title: 'SSH',
        section: 'ssh',
        fields: [
            { key: 'enabled', label: 'Включить SSH', type: 'checkbox', title: 'Включает подключение к удалённым серверам.' },
            { key: 'timeout_sec', label: 'Timeout sec', type: 'number', min: 1, max: 600, step: 1, title: 'Таймаут SSH-сессии в секундах.' },
            { key: 'default_key', label: 'Default key', type: 'text', title: 'Имя файла SSH-ключа по умолчанию.' },
            { key: 'servers', label: 'Серверы', type: 'array', title: 'Определение SSH-серверов (id, host, port, user, key и т.п.). Нажмите «Добавить», чтобы вписать новый сервер.' },
        ],
    },
    {
        title: 'Репо-карта',
        section: 'repo_map',
        fields: [
            { key: 'enabled', label: 'Включить репо-карту', type: 'checkbox', title: 'Включает статическую карту структуры кода.' },
            { key: 'max_tokens', label: 'Max tokens', type: 'number', min: 1, max: 1000000000, step: 1, title: 'Лимит токенов карты (1…1000000000).' },
        ],
    },
    {
        title: 'LLM',
        section: 'llm',
        fields: [
            { key: 'enabled', label: 'Включить LLM', type: 'checkbox', title: 'Включает работу с языковой моделью.' },
            { key: 'api_key', label: 'API-ключ', type: 'password', title: 'Секретный ключ вашего LLM-провайдера. Не показывайте его никому.' },
            { key: 'base_url', label: 'Base URL', type: 'text', title: 'OpenAI-совместимый адрес, например http://localhost:8080/v1' },
            { key: 'model', label: 'Модель', type: 'text', title: 'Имя модели, например Ornith-1.5-9B' },
            { key: 'backend', label: 'Backend', type: 'text', title: 'openai | anthropic | generic' },
            { key: 'auth_header', label: 'Auth header', type: 'text', title: 'Имя заголовка авторизации (по умолчанию Authorization).' },
            { key: 'auth_prefix', label: 'Auth prefix', type: 'text', title: 'Префикс авторизации (по умолчанию Bearer ).' },
            { key: 'frequency_penalty', label: 'Frequency penalty', type: 'number', min: -2, max: 2, step: 0.01, title: 'Штраф за повторяющиеся слова (−2…2).' },
            { key: 'loop_detector_enabled', label: 'Loop detector', type: 'checkbox', title: 'Защищает от бесконечного повторения инструментов.' },
            { key: 'max_reasoning_chars', label: 'Max reasoning chars', type: 'number', min: 0, max: 100000, step: 1, title: 'Максимум символов для рассуждений модели.' },
            { key: 'max_tokens', label: 'Max tokens', type: 'number', min: 0, max: 100000, step: 1, title: 'Максимум токенов в ответе.' },
            { key: 'max_tool_iterations', label: 'Max tool iterations', type: 'number', min: 0, max: 100, step: 1, title: 'Максимум вызовов инструментов за ход.' },
            { key: 'min_p', label: 'Min p', type: 'number', min: 0, max: 1, step: 0.01, title: 'Минимальная вероятность слова (0…1).' },
            { key: 'presence_penalty', label: 'Presence penalty', type: 'number', min: -2, max: 2, step: 0.01, title: 'Штраф за уже упомянутые темы (−2…2).' },
            { key: 'recent_tool_results_full', label: 'Recent tool results full', type: 'number', min: 0, max: 100, step: 1, title: 'Сколько последних результатов инструментов помнить.' },
            { key: 'repeat_last_n', label: 'Repeat last n', type: 'number', min: 0, max: 100, step: 1, title: 'Сколько последних токенов учитывать при штрафе повторов.' },
            { key: 'repeat_penalty', label: 'Repeat penalty', type: 'number', min: 0, max: 2, step: 0.01, title: 'Насколько не любить повторяться (0…2).' },
            { key: 'safety_margin', label: 'Safety margin', type: 'number', min: 0, max: 1, step: 0.01, title: 'Запас на неточность оценки длины ответа (0…1).' },
            { key: 'seed', label: 'Seed', type: 'number', min: 0, max: 1000000000, step: 1, title: 'Фиксированное число для воспроизводимости (или 0 = случайно).' },
            { key: 'n_ctx', label: 'N ctx', type: 'number', min: 1, max: 1000000000, step: 1, title: 'Размер контекста модели в токенах (должно совпадать с --ctx-size).' },
            { key: 'system_prompt', label: 'System prompt', type: 'text', title: 'Инструкция для модели о том, кто она и что делать.' },
            { key: 'temperature', label: 'Temperature', type: 'number', min: 0, max: 2, step: 0.01, title: 'Случайность ответа:越低 = тем предсказуемее (0…2).' },
            { key: 'timeout_sec', label: 'Timeout sec', type: 'number', min: 1, max: 3600, step: 1, title: 'Время ожидания ответа модели в секундах.' },
            { key: 'top_k', label: 'Top k', type: 'number', min: 0, max: 100, step: 1, title: 'Сколько кандидатов выбирать для следующего слова (0…100).' },
            { key: 'top_p', label: 'Top p', type: 'number', min: 0, max: 1, step: 0.01, title: 'Верхний порог вероятности для выбора слова (0…1).' },
            { key: 'vision', label: 'Vision', type: 'checkbox', title: 'Разрешить модели видеть картинки.' },
            { key: 'context_economy', label: 'Экономайзер контекста', type: 'checkbox', title: 'Сжимать старые результаты инструментов при заполнении окна >75%. Выключите для максимального попадания в KV-кэш.' },
            { key: 'cache_prompt', label: 'Cache prompt (llama.cpp)', type: 'checkbox', title: 'Удерживать KV-кэш промпта на сервере между запросами.' },
            { key: 'id_slot', label: 'ID слота KV-кэша', type: 'number', min: -1, max: 64, step: 1, title: '-1 = автовыбор сервером; >= 0 = фиксированный слот (субагенты используют id_slot + 1).' },
        ],
    },
    {
        title: 'Логирование',
        section: 'log',
        fields: [
            { key: 'level', label: 'Уровень', type: 'select', options: ['trace', 'debug', 'info', 'warn', 'error', 'critical'], title: 'trace = всё подряд, critical = только самое важное.' },
            { key: 'file', label: 'Файл', type: 'text', title: 'Имя файла журнала (по умолчанию log.txt).' },
        ],
    },
    {
        title: 'MCP',
        section: 'mcp',
        fields: [
            { key: 'enabled', label: 'Включить MCP', type: 'checkbox', title: 'Включает подключение внешних MCP-серверов.' },
            { key: 'servers', label: 'Серверы', type: 'array', title: 'Список URL MCP-серверов. Нажмите «Добавить», чтобы вписать адрес нового сервера, и «Удалить», чтобы убрать строку.' },
        ],
    },
    {
        title: 'Память',
        section: 'memory',
        fields: [
            { key: 'enabled', label: 'Включить память', type: 'checkbox', title: 'Включает долговременную память (запоминание важных фактов).' },
            { key: 'compact_min_records', label: 'Compact min records', type: 'number', min: 0, max: 100000, step: 1, title: 'Минимум записей перед сжатием памяти.' },
            { key: 'compact_ratio', label: 'Compact ratio', type: 'number', min: 0, max: 1, step: 0.01, title: 'Насколько агрессивно сжимать память (0…1).' },
            { key: 'default_category', label: 'Default category', type: 'text', title: 'Категория по умолчанию для новых заметок.' },
            { key: 'dir', label: 'Dir', type: 'text', title: 'Папка хранения памяти (относительно папки программы).' },
            { key: 'max_memory_bytes', label: 'Max memory bytes', type: 'number', min: 0, max: 10000000000, step: 1, title: 'Максимальный размер памяти в байтах.' },
            { key: 'recall_k', label: 'Recall k', type: 'number', min: 0, max: 100, step: 1, title: 'Сколько заметок возвращать при поиске (0…100).' },
            { key: 'dim', label: 'Dim (размер вектора)', type: 'number', min: 1, max: 100000, step: 1, title: 'Размерность векторов эмбеддера (например 1536).' },
            { key: 'hnsw', label: 'HNSW', type: 'checkbox', title: 'Использовать индекс HNSW для быстрого поиска по памяти.' },
            { key: 'hybrid', label: 'Hybrid', type: 'checkbox', title: 'Использовать гибридный поиск (вектор + ключевые слова).' },
            {
                title: 'Embedder',
                section: 'memory.embedder',
                nested: true,
                fields: [
                    { key: 'model', label: 'Model', type: 'text', placeholder: 'Например Ornith-1.5-9B', title: 'Имя модели векторизации текста.' },
                    { key: 'base_url', label: 'Base URL', type: 'text', placeholder: 'http://localhost:8080/v1/embeddings', title: 'OpenAI-совместимый адрес сервиса эмбеддингов.' },
                    { key: 'api_key', label: 'API-ключ', type: 'password', title: 'Секретный ключ сервиса эмбеддингов.' },
                    { key: 'dim', label: 'Dim', type: 'number', min: 1, max: 100000, step: 1, title: 'Размерность вектора (должна совпадать с памятью).' },
                    { key: 'timeout_sec', label: 'Timeout sec', type: 'number', min: 1, max: 3600, step: 1, title: 'Время ожидания запроса к эмбеддеру в секундах.' },
                ],
            },
            {
                title: 'HNSW',
                section: 'memory.hnsw',
                nested: true,
                fields: [
                    { key: 'M', label: 'M', type: 'number', min: 1, max: 100, step: 1, title: 'Максимум соседей при построении индекса.' },
                    { key: 'ef_construction', label: 'ef_construction', type: 'number', min: 1, max: 1000, step: 1, title: 'Размер кучи при построении индекса.' },
                    { key: 'ef_search', label: 'ef_search', type: 'number', min: 1, max: 1000, step: 1, title: 'Размер кучи при поиске.' },
                ],
            },
            {
                title: 'Hybrid',
                section: 'memory.hybrid',
                nested: true,
                fields: [
                    { key: 'enabled', label: 'Включить hybrid', type: 'checkbox', title: 'Включает гибридный поиск в памяти.' },
                    { key: 'keyword_weight', label: 'Keyword weight', type: 'number', min: 0, max: 1, step: 0.01, title: 'Вес поиска по ключевым словам в гибриде (0…1).' },
                ],
            },
        ],
    },
    {
        title: 'RAG',
        section: 'rag',
        fields: [
            { key: 'enabled', label: 'Включить RAG', type: 'checkbox', title: 'Включает генерацию ответов из ваших документов.' },
            { key: 'threshold', label: 'Threshold (порог релевантности)', type: 'number', min: 0, max: 1, step: 0.01, title: 'Порог совпадения: чем выше, тем увереннее модель берёт ответ из документов (0…1).' },
            {
                title: 'Index',
                section: 'rag.index',
                nested: true,
                fields: [
                    { key: 'dir', label: 'Dir', type: 'text', title: 'Папка с документами для RAG (относительно папки программы).' },
                    { key: 'threshold', label: 'Threshold', type: 'number', min: 0, max: 1, step: 0.01, title: 'Порог релевантности ответа из документов (0…1).' },
                    { key: 'dim', label: 'Dim (размер вектора)', type: 'number', min: 1, max: 100000, step: 1, title: 'Размерность векторов эмбеддера (должна совпадать с памятью).' },
                    { key: 'top_k', label: 'Top k', type: 'number', min: 0, max: 100, step: 1, title: 'Сколько фрагментов документов брать в ответ (0…100).' },
                    { key: 'incremental', label: 'Incremental', type: 'checkbox', title: 'Индексировать документы инкрементально (без перестройки всего).' },
                    {
                        title: 'Chunking',
                        section: 'rag.index.chunking',
                        nested: true,
                        fields: [
                            { key: 'chunk_overlap', label: 'chunk_overlap', type: 'number', min: 0, max: 10000, step: 1, title: 'Насколько фрагменты могут перекрываться (0…10000).' },
                            { key: 'chunk_size', label: 'chunk_size', type: 'number', min: 100, max: 100000, step: 1, title: 'Размер одного фрагмента документа.' },
                            { key: 'min_chunk_size', label: 'min_chunk_size', type: 'number', min: 1, max: 100000, step: 1, title: 'Минимальный размер фрагмента.' },
                        ],
                    },
                    {
                        title: 'HNSW',
                        section: 'rag.index.hnsw',
                        nested: true,
                        fields: [
                            { key: 'M', label: 'M', type: 'number', min: 1, max: 100, step: 1, title: 'Максимум соседей при построении индекса.' },
                            { key: 'ef_construction', label: 'ef_construction', type: 'number', min: 1, max: 1000, step: 1, title: 'Размер кучи при построении индекса.' },
                            { key: 'ef_search', label: 'ef_search', type: 'number', min: 1, max: 1000, step: 1, title: 'Размер кучи при поиске.' },
                        ],
                    },
                    {
                        title: 'Hybrid',
                        section: 'rag.index.hybrid',
                        nested: true,
                        fields: [
                            { key: 'enabled', label: 'Включить hybrid', type: 'checkbox', title: 'Включает гибридный поиск в индексе RAG.' },
                            { key: 'keyword_weight', label: 'Keyword weight', type: 'number', min: 0, max: 1, step: 0.01, title: 'Вес поиска по ключевым словам в гибриде (0…1).' },
                        ],
                    },
                    {
                        title: 'Sources',
                        section: 'rag.index.sources',
                        nested: true,
                        fields: [
                            { key: 'exclude_globs', label: 'exclude_globs', type: 'array', title: 'Глобы-исключения (какие файлы не индексировать).' },
                            { key: 'include_ext', label: 'include_ext', type: 'array', title: 'Расширения файлов, которые индексировать (например .cpp, .md).' },
                            { key: 'include_globs', label: 'include_globs', type: 'array', title: 'Глобы-включения (какие файлы брать).' },
                            { key: 'max_file_bytes', label: 'max_file_bytes', type: 'number', min: 0, max: 1000000000, step: 1, title: 'Максимальный размер файла для индексации в байтах.' },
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
            { key: 'max_frame_ms', label: 'Max frame ms', type: 'number', min: 0, max: 10000, step: 1, title: 'Максимальное время одного кадра (0…10000).' },
            { key: 'tick_hz', label: 'Tick hz', type: 'number', min: 0, max: 1000, step: 1, title: 'Частота тиков в секундах (0…1000).' },
        ],
    },
    {
        title: 'Хранилище',
        section: 'storage',
        fields: [
            { key: 'chats_dir', label: 'Chats dir', type: 'text', title: 'Папка хранения чатов (относительно папки программы).' },
        ],
    },
    {
        title: 'Инструменты',
        section: 'tools',
        fields: [
            { key: 'default_enabled', label: 'default_enabled', type: 'array', title: 'Инструменты, включённые по умолчанию (список имён).' },
            { key: 'disabled', label: 'disabled', type: 'array', title: 'Инструменты, которые вообще не включаются (жёсткий бан).' },
        ],
    },
    {
        title: 'WebSocket',
        section: 'ws',
        fields: [
            { key: 'enabled', label: 'Включить WebSocket', type: 'checkbox', title: 'Включает живую связь с чатом.' },
            { key: 'host', label: 'Host', type: 'text', title: 'Адрес WebSocket-сервера.' },
            { key: 'port', label: 'Port', type: 'number', min: 1, max: 65535, step: 1, title: 'Портовый номер (1–65535).' },
            { key: 'path', label: 'Path', type: 'text', title: 'Путь WebSocket-эндпоинта (например /ws).' },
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
        // Редактор массива строк — читаем значения из строк списка.
        const rows = inp.querySelectorAll('.settings-array-row');
        const arr = [];
        for (const row of rows) {
            const val = row.querySelector('input');
            if (val && val.value.trim()) arr.push(val.value.trim());
        }
        return arr;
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
        const rows = inp.querySelectorAll('.settings-array-row');
        const arr = (value || []).map(v => String(v));
        rows.forEach((row, i) => {
            const val = row.querySelector('input');
            val.value = (i < arr.length) ? arr[i] : '';
        });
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
        // Редактор массива строк — список строк с кнопками «Добавить» / «Удалить».
        const list = document.createElement('div');
        list.className = 'settings-array';

        const addBtn = document.createElement('button');
        addBtn.type = 'button';
        addBtn.className = 'settings-array__add';
        addBtn.textContent = 'Добавить';
        addBtn.addEventListener('click', () => {
            const rows = list.querySelectorAll('.settings-array-row');
            const last = rows[rows.length - 1] || null;
            const newRow = document.createElement('div');
            newRow.className = 'settings-array-row';
            const inp = document.createElement('input');
            inp.type = 'text';
            inp.className = 'settings-input';
            inp.dataset.field = section.section + '.' + field.key;
            inp.dataset.section = section.section;
            if (field.placeholder) inp.placeholder = field.placeholder;
            newRow.appendChild(inp);
            list.appendChild(newRow);
            if (last) last.scrollIntoView({ block: 'nearest' });
        });
        list.appendChild(addBtn);

        const removeBtn = document.createElement('button');
        removeBtn.type = 'button';
        removeBtn.className = 'settings-array__remove';
        removeBtn.textContent = 'Удалить';
        removeBtn.addEventListener('click', () => {
            const rows = list.querySelectorAll('.settings-array-row');
            if (rows.length > 0) rows[rows.length - 1].remove();
        });
        list.appendChild(removeBtn);

        // Применяем сохранённые значения к строкам.
        const raw = values?.[section.section]?.[field.key];
        const arr = Array.isArray(raw) ? raw : [];
        arr.forEach((v, i) => {
            const newRow = document.createElement('div');
            newRow.className = 'settings-array-row';
            const inp = document.createElement('input');
            inp.type = 'text';
            inp.className = 'settings-input';
            inp.dataset.field = section.section + '.' + field.key;
            inp.dataset.section = section.section;
            if (field.placeholder) inp.placeholder = field.placeholder;
            if (v !== undefined && v !== '') inp.value = v;
            if (field.title) inp.title = field.title;
            newRow.appendChild(inp);
            list.appendChild(newRow);
        });

        control.appendChild(list);
    } else if (field.nested) {
        // Вложенная подформа — рисуем её как отдельный блок с заголовком.
        const sub = document.createElement('div');
        sub.className = 'settings-subform';

        const subTitle = document.createElement('h3');
        subTitle.className = 'settings-subform__title';
        subTitle.textContent = field.title;
        sub.appendChild(subTitle);

        for (const subField of field.fields) {
            sub.appendChild(renderRow(section, subField, values));
        }
        control.appendChild(sub);
    } else {
        const inp = document.createElement('input');
        inp.type = field.type;
        inp.className = 'settings-input';
        inp.dataset.field = section.section + '.' + field.key;
        inp.dataset.section = section.section;
        if (field.placeholder) inp.placeholder = field.placeholder;
        if (field.title) inp.title = field.title;
        applyValue(field, inp, values?.[section.section]?.[field.key]);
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
        // Синхронизируем видимость режима картинок с llm.vision.
        if (data && data.llm && data.llm.vision !== undefined) {
            state.visionEnabled = Boolean(data.llm.vision);
        }
        syncVisionUI();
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

// Синхронизация видимости режима картинок с llm.vision.
// При изменении checkbox 'vision' в настройках — сразу обновляем UI.
const _visionCheckbox = document.querySelector('input.settings-input.settings-checkbox[data-field="llm.vision"]');
if (_visionCheckbox) {
    _visionCheckbox.addEventListener('change', () => {
        syncVisionUI();
    });
}

const saveBtn = document.querySelector('#settings-page-save');
if (saveBtn) saveBtn.addEventListener('click', saveConfig);

// При загрузке: если `.settings-page` в DOM — сразу openSettingsPage() + renderBody.
if (document.querySelector('.settings-page')) {
    renderBody(_configValues);
    openSettingsPage();
}
