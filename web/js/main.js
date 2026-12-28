// main.js — точка входа. Собирает модули и «верхнюю» проводку UI.
import { api } from './utils.js';
import {
    app, inputEl, sendBtn, chatSearchEl,
    btnToggle, btnNewChat, btnClear, btnExport, state, btnStop,
    WD_INPUT, WD_GO, WD_HINT,
} from './store.js';
import {
    autoResize, updateSendState, submitMessage, sendChat, sendStop,
    bindImageHandlers, renderPreviews, syncVisionUI,
} from './composer.js';
import { renderMessages, bindAutoScroll } from './messages.js';
import {
    loadChatList, createChat, selectChat, exportChat, renderChatList,
} from './chats.js';
import { connectWS } from './ws.js';
import { setWorkingDirUI, showWorkingDir } from './working-dir.js';
import { initFolders, loadFolders as loadFoldersTree, setSelectedFolderId } from './folders.js';

async function init() {
    bindImageHandlers();
    bindAutoScroll();
    autoResize();
    updateSendState();
    renderPreviews();
    connectWS();

    // Папки: загружаем корневое дерево, выбираем корень как текущую папку.
    // console.log('[main] init: starting folder load');
    setSelectedFolderId('root');
    await loadFoldersTree();
    initFolders();
    // console.log('[main] init: folder load done');

    // Синхронизируем видимость режима картинок с llm.vision в config.json.
    // Если vision=false — прикрепление картинок заблокировано.
    try {
        const cfgResp = await api('GET', '/api/config');
        if (cfgResp && cfgResp.llm && cfgResp.llm.vision !== undefined) {
            state.visionEnabled = Boolean(cfgResp.llm.vision);
        }
        syncVisionUI();
    } catch (_) {
        // API недоступен при тестировании фронтенда в браузере — оставляем дефолт.
    }

    await loadChatList();
    if (state.chats.length === 0) await createChat();
    else                          await selectChat(state.chats[0].id);

    // Показываем текущую рабочую директорию агента (через API /api/working-directory).
    const wdResp = await api('GET', '/api/working-directory');
    if (wdResp && wdResp.ok) {
        showWorkingDir(wdResp.cwd);
    } else {
        // API недоступен/ошибка — просто оставляем пустое поле и кнопку активной.
        WD_INPUT.value = '';
        WD_GO.disabled = false;
    }

    inputEl.focus();
}

// ---------- Wiring ----------
btnToggle.addEventListener('click', () => {
    if (window.matchMedia('(max-width: 720px)').matches) app.classList.toggle('sidebar-open');
    else                                                 app.classList.toggle('sidebar-collapsed');
});
btnNewChat.addEventListener('click', createChat);
btnClear.addEventListener('click', () => renderMessages([]));
btnExport.addEventListener('click', exportChat);
// Кнопка «Стоп» — шлём сигнал на сервер прервать текущий ход агента.
if (btnStop) {
    btnStop.addEventListener('click', () => sendStop());
}
chatSearchEl.addEventListener('input', () => renderChatList(chatSearchEl.value));

inputEl.addEventListener('input', () => { autoResize(); updateSendState(); });
inputEl.addEventListener('keydown', e => {
    if (e.key === 'Enter' && !e.shiftKey) { e.preventDefault(); submitMessage(); }
});
sendBtn.addEventListener('click', submitMessage);

// Чипсы из welcome шлют 'chip:pick' из messages.js — ловим и подставляем в input.
document.addEventListener('chip:pick', e => {
    inputEl.value = e.detail;
    autoResize(); updateSendState(); inputEl.focus();
});

// На ресайз окна — прибираем класс сайдбара, чтобы флаг не «подвис».
window.addEventListener('resize', () => {
    const isMobile = window.matchMedia('(max-width: 720px)').matches;
    if (!isMobile) app.classList.remove('sidebar-open');
});

// Переключение темы: кликаем ТОЛЬКО по кнопке #btn-theme.
document.addEventListener('click', function (e) {
    const btn = document.getElementById('btn-theme');
    if (!btn || !btn.contains(e.target)) return;
    const theme = document.documentElement.dataset.theme;
    const next = theme === 'light' ? 'dark' : 'light';
    document.documentElement.dataset.theme = next;
    try { localStorage.setItem('sham.theme', next); } catch (_) {}
});

// Кнопка «Настройки» открывает страницу web/setting.html (settings-page.js).

init();
