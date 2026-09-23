// settings.js — модальное окно настроек приложения.
//
// Данные-ориентированный подход: каждая секция описывается списком полей с типом,
// валидацией и подсказкой. Модалка всегда показывает актуальные ключи конфига,
// а добавление нового параметра = один объект в SCHEMA (без правки HTML).
//
// При сохранении отправляем на бэкенд «свернутый» конфиг — только те секции,
// значения которых реально не пустые. Это экономит трафик и не ломает типизацию
// значений в JSON-файле.
import { btnSettings, settingsOverlayEl, settingsModalEl } from './store.js';
import { api } from './utils.js';

export const SCHEMA = [
    {
        title: 'Логирование',
        section: 'log',
        fields: [
            { key: 'level', label: 'Уровень логов', type: 'select',
              options: ['trace', 'debug', 'info', 'warn', 'error', 'critical'], placeholder: 'Выберите уровень' },
            { key: 'file',  label: 'Файл лога', type: 'text', placeholder: 'logs/sham.log' },
        ],
    },
    {
        title: 'LLM-модель',
        section: 'llm',
        fields: [
            { key: 'enabled', label: 'Включить модель', type: 'checkbox', default: true, note: 'Читается один раз при старте — применится после перезапуска.' },
            { key: 'base_url', label: 'Base URL', type: 'text', placeholder: 'http://localhost:8080' },
            { key: 'api_key',  label: 'API-ключ', type: 'password', placeholder: '' },
            { key: 'model',    label: 'Модель', type: 'text', placeholder: 'Ornith-1.5-9B-Q8_0' },
            { key: 'vision',   label: 'Видение (картинки)', type: 'checkbox', default: true, note: 'Читается один раз при старте — применится после перезапуска.' },
            { key: 'timeout_sec', label: 'Таймаут, сек', type: 'number', min: 1, max: 3600, step: 1 },
            { key: 'max_tokens', label: 'Макс. токенов', type: 'number', min: 1, step: 1 },
            { key: 'temperature', label: 'Температура', type: 'range', min: 0, max: 2, step: 0.1 },
        ],
    },
    {
        title: 'HTTP-сервер',
        section: 'http',
        fields: [
            { key: 'enabled', label: 'Включить сервер', type: 'checkbox', default: true, note: 'Требует перезапуска для применения.' },
            { key: 'host',    label: 'Host', type: 'text', placeholder: '0.0.0.0' },
            { key: 'port',    label: 'Порт', type: 'number', min: 1, max: 65535, step: 1 },
        ],
    },
    {
        title: 'WebSocket-сервер',
        section: 'ws',
        fields: [
            { key: 'enabled', label: 'Включить сервер', type: 'checkbox', default: true, note: 'Требует перезапуска для применения.' },
            { key: 'host',    label: 'Host', type: 'text', placeholder: '0.0.0.0' },
            { key: 'port',    label: 'Порт', type: 'number', min: 1, max: 65535, step: 1 },
            { key: 'path',    label: 'Путь', type: 'text', placeholder: '/ws' },
        ],
    },
];

// --- DOM-вспомогатель -----------------------------------------------------
function el(tag, cls, html) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (html != null) e.innerHTML = html;
    return e;
}

function fieldFor(key) {
    for (const section of SCHEMA)
        for (const f of section.fields)
            if (f.key === key) return f;
    return null;
}

// Читает «чистое» значение из DOM-узла поля.
function readFieldValue(field, node) {
    if (field.type === 'checkbox') return node.checked ? true : '';
    // text / password / number — всё это <input>, .value.trim() достаточно.
    const raw = (node.value ?? '').trim();
    if (raw === '') return '';
    // Числа сохраняем как числа, чтобы Config::Set сохранил тип в JSON.
    if (!isNaN(Number(raw))) return Number(raw);
    return raw;
}

// Применяет значение к инпуту: для checkbox — checked, иначе — .value.
function applyValue(input, type, saved, def) {
    if (type === 'checkbox') {
        // Учитываем boolean, number, строковые представления.
        if (saved === undefined || saved === null) {
            input.checked = !!def;
        } else {
            input.checked = saved === true || saved === 1
                         || saved === '1' || saved === 'true';
        }
        return;
    }
    // Для text/select/password/number/range подставляем сохранённое значение как строку,
    // а если его нет (ключ ещё не задан) — дефолт из SCHEMA.
    if (saved !== undefined && saved !== null) {
        input.value = typeof saved === 'number' ? String(saved) : saved;
    } else if (type === 'range') {
        // Range без сохранённого значения и дефолта — ставим min, чтобы слайдер имел валидную позицию.
        if (def != null) input.value = String(def);
        else if (input.min != null && input.min !== '') input.value = String(input.min);
    }
}

// Рендер одной строки поля: подпись + input/select/checkbox (+ подсказка).
function renderRow(section, field, values) {
    const row = el('label', 'settings-row');
    const label = el('span', 'settings-row__label', field.label);
    if (field.key === 'api_key') label.textContent += ' 🔒';
    row.appendChild(label);

    let input;
    if (field.type === 'checkbox') {
        input = document.createElement('input');
        input.type = 'checkbox';
    } else if (field.type === 'select') {
        input = el('select', 'settings-input');
        if (field.placeholder) {
            const ph = document.createElement('option');
            ph.value = '';
            ph.textContent = field.placeholder;
            input.appendChild(ph);
        }
        for (const opt of field.options) {
            const o = document.createElement('option');
            o.value = opt;
            o.textContent = opt;
            input.appendChild(o);
        }
    } else if (field.type === 'range') {
        input = el('input', 'settings-input settings-input--range');
        input.type = 'range';
    } else {
        // text / password / number — все валидны для <input>.
        input = el('input', 'settings-input');
        input.type = field.type;
    }

    if (field.min != null)  input.min  = String(field.min);
    if (field.max != null)  input.max  = String(field.max);
    if (field.step != null) input.step = String(field.step);

    // Полный путь ключа, например 'log.level'. Именно его понимает collectChanges.
    input.dataset.field = `${section.section}.${field.key}`;

    // Значение берём из соответствующей секции конфига, а не из корня.
    const sectionValues = values[section.section] || {};
    applyValue(input, field.type, sectionValues[field.key], field.default);

    row.appendChild(input);

    if (field.note) {
        const hint = el('span', 'settings-hint', field.note);
        row.appendChild(hint);
        return row;
    }

    // Для остальных текстовых/секретных полей — подсказка о хранении.
    if ((field.type === 'password' || field.type === 'text') && field.key !== 'base_url') {
        const hint = el('span', 'settings-hint', 'Вводится в открытом виде, но сохраняется как секрет.');
        row.appendChild(hint);
    }

    return row;
}

// Рендерит секцию: заголовок + строки полей.
function renderSection(section, values) {
    const wrap = el('div', 'settings-section');
    wrap.appendChild(el('h3', 'settings-section__title', section.title));
    for (const field of section.fields) wrap.appendChild(renderRow(section, field, values));
    return wrap;
}

// Рендерит всё тело модалки из SCHEMA + сохранённых значений.
function renderBody(values) {
    const body = settingsModalEl.querySelector('#settings-body');
    if (!body) return;
    body.innerHTML = '';   // очищаем перед рендером, чтобы не дублировать секции
    for (const section of SCHEMA) body.appendChild(renderSection(section, values));
}

// --- Состояние ------------------------------------------------------------
let _configValues = {};   // последнее полное состояние конфига из /api/config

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

// Собирает «свёрнутый» конфиг: секция присутствует, только если у неё есть непустые поля.
function collectChanges() {
    const changes = {};
    for (const section of SCHEMA) {
        if (!section.section) continue;
        const inputs = settingsModalEl.querySelectorAll(
            `.settings-input[data-field^="${section.section}."]`);
        if (inputs.length === 0) continue;

        const payload = {};
        for (const inp of inputs) {
            // Из 'log.level' берём только 'level'.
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

// Сохраняет изменения на бэкенд. При успехе перезагружает конфиг целиком и перерисовывает,
// чтобы отразить дефолты (например, снятая галочка disabled → '') и обновить остальные поля.
async function saveConfig() {
    const body = collectChanges();
    if (!body) return;

    const errEl = settingsModalEl.querySelector('#settings-error');
    if (errEl) errEl.textContent = '';

    try {
        await api('POST', '/api/config', body);   // бросает, если сервер вернёт r.ok === false
        _configValues = {};                        // сбрасываем кэшированное состояние
        await loadConfig();                       // дождались ответа и перерисовали форму целиком

        const saveBtn = settingsModalEl.querySelector('#btn-settings-save');
        if (saveBtn) {
            saveBtn.classList.add('saved');
            setTimeout(() => saveBtn.classList.remove('saved'), 1500);
        }
    } catch (e) {
        // Ошибка сети или валидации — показываем сообщение пользователю.
        if (errEl) errEl.textContent = `Не удалось сохранить: ${e.message}`;
    }
}

// --- Управление окном -----------------------------------------------------
function openSettingsModal() {
    if (!settingsOverlayEl || !settingsModalEl) return;
    settingsOverlayEl.style.display = 'flex';
    settingsModalEl.style.display = 'flex';
    // Фокус на первое поле ввода для доступности.
    const first = settingsModalEl.querySelector('input, select');
    if (first) setTimeout(() => first.focus(), 0);
}

function closeSettingsModal() {
    if (!settingsOverlayEl || !settingsModalEl) return;
    settingsOverlayEl.style.display = 'none';
    settingsModalEl.style.display = 'none';
    // Очищаем ошибки/индикаторы между открытием.
    const errEl = settingsModalEl.querySelector('#settings-error');
    const saveBtn = settingsModalEl.querySelector('#btn-settings-save');
    if (errEl) errEl.textContent = '';
    if (saveBtn) saveBtn.classList.remove('saved');
}

// --- Wiring ---------------------------------------------------------------
if (btnSettings) btnSettings.addEventListener('click', openSettingsModal);

const closeBtn = settingsModalEl?.querySelector('#btn-settings-close');
if (closeBtn) {
    closeBtn.addEventListener('click', e => { e.stopPropagation(); closeSettingsModal(); });
}

// Кнопка «Отмена» — закрывает модалку без сохранения (состояние остаётся в полях).
const cancelBtn = settingsModalEl?.querySelector('#btn-settings-cancel');
if (cancelBtn) {
    cancelBtn.addEventListener('click', e => { e.stopPropagation(); closeSettingsModal(); });
}

// Клик по фону закрывает модалку.
if (settingsOverlayEl) {
    settingsOverlayEl.addEventListener('mousedown', e => {
        if (e.target === settingsOverlayEl) closeSettingsModal();
    });
}

// Кнопка «Сохранить» внутри модалки — отдельный обработчик, чтобы не путать с #btn-settings.
const saveBtn = settingsModalEl?.querySelector('#btn-settings-save');
if (saveBtn) {
    saveBtn.addEventListener('click', e => { e.stopPropagation(); saveConfig(); });
}

// Esc закрывает модалку.
document.addEventListener('keydown', e => {
    if (e.key === 'Escape'
        && settingsOverlayEl
        && settingsOverlayEl.style.display !== 'none'
        && settingsOverlayEl.style.display !== '') {
        closeSettingsModal();
    }
});

// Инициализация: сразу пытаемся подгрузить конфиг с сервера.
loadConfig();