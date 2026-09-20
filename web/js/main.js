// main.js — точка входа (entry). Собирает слои и привязывает «верхний» UI.
// Всё остальное (state, данные, рендер, композер, WebSocket) уже разнесено по слоям.
import { app, chatSearch, inputEl, sendBtn, btnToggle, btnNewChat, btnClear, btnExport, state } from './store.js';
import { showWelcome, autoResize, updateSendState, submitMessage, bindImageHandlers } from './composer.js';
import { renderPreviews, renderMessages } from './render.js';
import { loadChatList, createChat, selectChat, connectWS, exportChat, renderChatList } from './messaging.js';

async function init() {
    showWelcome();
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

// ---------- Wiring: верхние кнопки и ввод ----------
btnToggle.addEventListener('click', () => {
    if (window.matchMedia('(max-width: 720px)').matches) app.classList.toggle('sidebar-open');
    else                                                 app.classList.toggle('sidebar-collapsed');
});
btnNewChat.addEventListener('click', createChat);
btnClear.addEventListener('click', () => renderMessages([], { showWelcome: true }));
btnExport.addEventListener('click', exportChat);
chatSearch.addEventListener('input', () => renderChatList(chatSearch.value));

inputEl.addEventListener('input', () => { autoResize(); updateSendState(); });
inputEl.addEventListener('keydown', e => {
    if (e.key === 'Enter' && !e.shiftKey) { e.preventDefault(); submitMessage(); }
});
sendBtn.addEventListener('click', submitMessage);

init();
