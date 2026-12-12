// tools-page.js — standalone-страница управления инструментами (Tool Manager).
//
// Открывает WebSocket, запрашивает список инструментов (GET {type:"tools"}),
// рендерит toggle-список и обновляет его в реальном времени по broadcast
// {type:"tools_list"}. Vanilla JS, без jQuery.
//
// ВАЖНО: коннект берём из shared ws.js (connectWS), а входящие события — через
// handleServerMessage. Это позволяет выжить реконнекту: после перезагрузки сокета
// state.ws уже указывает на новый сокет, и новый хендлер ловит broadcast.

import { connectWS, handleServerMessage } from './ws.js';
import { state, toolsPageMainEl, toolsPageStatusEl } from './store.js';

// --- Переключение ---------------------------------------------------------
function onToggle(name, enabled) {
    const action = enabled ? 'enable' : 'disable';
    try {
        state.ws.send(JSON.stringify({ type: 'tools', action, payload: { tools: [name] } }));
    } catch (e) {
        setStatus('✕ Ошибка подключения: ' + e.message);
    }
}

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

    if (state.toolsList.length === 0) {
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
    input.addEventListener('change', () => onToggle(t.name, input.checked));
    row.appendChild(input);

    return row;
}

// --- WebSocket ------------------------------------------------------------
function connect() {
    // Инициализируем сокет через shared-коннект. При реконнекте state.ws сам
    // перепривяжется на новый сокет, и мы заново попросим список тулов.
    connectWS();

    const open = () => {
        try {
            state.ws.send(JSON.stringify({ type: 'tools' }));
        } catch (e) {
            setStatus('✕ Ошибка подключения: ' + e.message);
        }
    };

    // Хендлер broadcast tools_list — прицепляем сразу, независимо от того, открыт
    // сокет в этот момент или нет (первый запуск: socket ещё handshake-ится).
    if (state.ws) {
        state.ws.addEventListener('message', e => {
            try {
                handleServerMessage(e.data);
                render();
            } catch (err) {
                console.warn('[tools] message handler', err);
            }
        });
    }

    // Если сокет уже есть (первый запуск) — сразу рисуем текущий список.
    if (state.ws && state.ws.OPEN) {
        open();
        render();
        return;
    }

    // Иначе ждём, пока shared-коннект поставит открытый сокет, и попросим список.
    const check = () => {
        if (state.ws && state.ws.OPEN) {
            open();
            render();
        } else {
            setTimeout(check, 100);
        }
    };
    setTimeout(check, 100);
}

// --- Wiring ---------------------------------------------------------------
if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', connect);
} else {
    connect();
}
