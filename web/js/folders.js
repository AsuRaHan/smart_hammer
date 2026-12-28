// folders.js — UI-компонент папок: дерево в sidebar, создание, реномен, удаление.
import { state, chatListEl, chatTitleEl } from './store.js';
import { selectChat } from './chats.js';
import * as folderApi from './folderApi.js';

const folderTreeEl = document.getElementById('folder-tree');

// ---- Вспомогательные ----

function escapeHtml(str) {
    return String(str ?? '')
        .replace(/&/g, '&amp;')
        .replace(/</g, '&lt;')
        .replace(/>/g, '&gt;')
        .replace(/"/g, '&quot;')
        .replace(/'/g, '&#39;');
}

function fmtTime(iso) {
    if (!iso) return '';
    const d = new Date(iso);
    if (isNaN(d.getTime())) return '';
    return d.toLocaleTimeString('ru-RU', { hour: '2-digit', minute: '2-digit' });
}

function chatCountFor(folderId) {
    // Чаты корня: state.chats; иначе фильтр по folderId.
    if (!folderId || folderId === 'root') return state.chats.length;
    return state.chats.filter(c => c.folderId === folderId).length;
}

// ---- Рендер дерева ----

let dropHintEl = null;
function getDropHint() {
    if (!dropHintEl) dropHintEl = document.getElementById('folder-drop-hint');
    return dropHintEl;
}

function showDropHint(msg) {
    const el = getDropHint();
    if (!el) return;
    el.hidden = false;
    el.querySelector('span').textContent = msg;
}
function hideDropHint() {
    const el = getDropHint();
    if (!el) return;
    el.hidden = true;
}

function folderNodeHtml(folder, depth) {
    const indent = '&nbsp;'.repeat(depth * 2);
    const isRoot = folder.id === 'root';
    const count = chatCountFor(folder.id);
    const name = escapeHtml(folder.name);
    const countText = count > 0 ? `<span class="folder__count">(${count})</span>` : '';
    const actions = buildActions(folder.id);
    return `
        <div class="folder-node" data-folder-id="${escapeHtml(folder.id)}" data-depth="${depth}">
            <div class="folder__row">
                <span class="folder__indent">${indent}</span>
                <span class="folder__name">${name}</span>
                ${countText}
                <span class="folder__actions">${actions}</span>
            </div>
        </div>`;
}

function buildActions(folderId) {
    if (folderId === 'root') {
        return `<button class="folder__action folder__action--create" type="button" title="Новая папка">+</button>`;
    }
    return `
        <button class="folder__action folder__action--rename" type="button" title="Переименовать">✎</button>
        <button class="folder__action folder__action--delete" type="button" title="Удалить">✕</button>`;
}

function renderFolderTree(parentId) {
    if (!folderTreeEl) return;
    // console.log('[folders] renderFolderTree called, parentId =', parentId, 'state.folders.length =', state.folders.length);
    let html = '';
    try {
        // parentId: '' or 'root' → корень (показываем всё), иначе — папки с таким parentId.
        const isRoot = parentId === '' || parentId === 'root';
        const folders = isRoot ? state.folders : state.folders.filter(f => f.parentId === parentId);
        // Корень всегда первый
        const root = state.folders.find(f => f.id === 'root');
        if (root) html += folderNodeHtml(root, 0);
        // Дочерние папки (исключаем корень, чтобы он не повторился).
        for (const f of folders.filter(f => f.id !== 'root')) html += folderNodeHtml(f, 1);
        // console.log('[folders] renderFolderTree built html with', (html.match(/folder__row/g) || []).length, 'rows');
    } catch (e) {
        console.error('[folders] renderFolderTree:', e);
        html = `<div class="folder-empty">Ошибка загрузки папок</div>`;
    }
    folderTreeEl.innerHTML = html;

    // Attach handlers
    folderTreeEl.querySelectorAll('.folder-node').forEach(node => {
        node.ondragover = e => { e.preventDefault(); };
        node.ondragenter = e => { e.preventDefault(); node.classList.add('drag-over'); showDropHint('Отпусти — переместить чат в эту папку'); };
        node.ondragleave = e => { node.classList.remove('drag-over'); hideDropHint(); };
        node.ondrop = e => { e.preventDefault(); node.classList.remove('drag-over'); hideDropHint(); onFolderDrop(e, node); };
    });

    // Глобальная подсветка подсказки, пока чат перетаскивают над деревом папок.
    document.addEventListener('dragenter', e => {
        if (e.dataTransfer && e.dataTransfer.types && e.dataTransfer.types.includes('text/plain')) {
            showDropHint('Отпусти — переместить чат в эту папку');
        }
    });
    document.addEventListener('dragleave', () => { hideDropHint(); });
    document.addEventListener('drop', () => { hideDropHint(); });
    folderTreeEl.querySelectorAll('.folder__action--create').forEach(btn => {
        btn.addEventListener('click', openCreateDialog);
    });
    folderTreeEl.querySelectorAll('.folder__action--rename').forEach(btn => {
        btn.addEventListener('click', () => startRename(btn.closest('.folder-node')));
    });
    folderTreeEl.querySelectorAll('.folder__action--delete').forEach(btn => {
        btn.addEventListener('click', () => startDelete(btn.closest('.folder-node')));
    });
    // console.log('[folders] renderFolderTree done, innerHTML length =', html.length);
}

// ---- Выбор папки ----

export function setSelectedFolderId(id) {
    state.selectedFolderId = id;
    // Выделение в sidebar
    document.querySelectorAll('.folder-node').forEach(n => {
        n.classList.toggle('folder__selected', n.dataset.folderId === String(id));
    });
    // Если открыт чат — пересчитаем количество и обновим заголовок
    const sum = state.chats.find(c => c.id === state.activeChatId);
    if (sum) {
        chatTitleEl.textContent = sum.title;
    }
    // При переключении папки перезагружаем чаты (chats.js делает это отдельно)
}

// ---- Создание ----

let createDialogEl = null;

function openCreateDialog() {
    if (createDialogEl) return;
    const div = document.createElement('div');
    div.className = 'folder-dialog';
    div.innerHTML = `
        <div class="folder-dialog__backdrop"></div>
        <div class="folder-dialog__panel">
            <h3 class="folder-dialog__title">Новая папка</h3>
            <p class="folder-dialog__hint">Введите название папки.</p>
            <input class="folder-dialog__input" id="folder-name-input" type="text"
                   placeholder="Название папки" autocomplete="off" maxlength="64" />
            <div class="folder-dialog__row">
                <button class="folder-dialog__btn folder-dialog__btn--cancel" type="button">Отмена</button>
                <button class="folder-dialog__btn folder-dialog__btn--ok" type="button">Создать</button>
            </div>
        </div>`;
    document.body.appendChild(div);
    createDialogEl = div;

    const input = div.querySelector('#folder-name-input');
    const cancelBtn = div.querySelector('.folder-dialog__btn--cancel');
    const okBtn = div.querySelector('.folder-dialog__btn--ok');

    function close() {
        if (createDialogEl) { createDialogEl.remove(); createDialogEl = null; }
    }

    cancelBtn.addEventListener('click', close);
    okBtn.addEventListener('click', async () => {
        const name = input.value.trim();
        if (!name) { input.focus(); return; }
        try {
            await folderApi.createFolder(name, state.selectedFolderId ?? 'root');
            close();
            await loadFolders(state.selectedFolderId ?? '');
        } catch (e) {
            console.error('[folders] createFolder:', e);
            alert('Не удалось создать папку');
        }
    });
    // Escape closes
    div.addEventListener('keydown', e => { if (e.key === 'Escape') close(); });
    input.focus();
}

// ---- Реномен ----

async function startRename(node) {
    const id = node.dataset.folderId;
    if (id === 'root') return;
    const folder = state.folders.find(f => f.id === id);
    if (!folder) return;
    const newName = prompt('Переименовать папку:', folder.name);
    if (newName === null) return;
    const trimmed = newName.trim();
    if (!trimmed) return;
    try {
        await folderApi.updateFolder(id, trimmed);
        await loadFolders(state.selectedFolderId ?? '');
    } catch (e) {
        console.error('[folders] updateFolder:', e);
        alert('Не удалось переименовать папку');
    }
}

// ---- Удаление ----

async function startDelete(node) {
    const id = node.dataset.folderId;
    if (id === 'root') return;
    if (!confirm('Удалить папку и все вложенные? Это необратимо.')) return;
    try {
        await folderApi.deleteFolder(id);
        await loadFolders(state.selectedFolderId ?? '');
    } catch (e) {
        console.error('[folders] deleteFolder:', e);
        alert('Не удалось удалить папку');
    }
}

// ---- Загрузка ----

export async function loadFolders() {
    try {
        const parentId = state.selectedFolderId;
        // console.log('[folders] loadFolders() called, parentId =', parentId);
        const folders = await folderApi.loadFolders(parentId);
        // console.log('[folders] loadFolders() got', folders.length, 'folders');
        state.folders = folders;
        renderFolderTree(parentId);
        // console.log('[folders] renderFolderTree done, state.folders.length =', state.folders.length);
    } catch (e) {
        console.error('[folders] loadFolders:', e);
        if (folderTreeEl) folderTreeEl.innerHTML = '<div class="folder-empty">Ошибка загрузки папок</div>';
    }
}

// ---- Init ----

export function initFolders() {
    // Инициально показываем корень + его вложенные папки.
    // console.log('[folders] initFolders() called, selectedFolderId =', state.selectedFolderId);
    renderFolderTree(state.selectedFolderId ?? 'root');
}

// ---- Drag & drop: чат → папка ----

async function onChatDrop(e, chatId) {
    e.preventDefault();
    if (state.dragChatId === null) return;
    const fromId = state.dragChatId;
    state.dragChatId = null;
    if (fromId === chatId) return;

    const targetFolder = state.selectedFolderId ?? 'root';
    try {
        await folderApi.moveChat(fromId, targetFolder);
        await loadFolders(state.selectedFolderId ?? '');
        if (state.activeChatId === fromId) {
            const moved = state.chats.find(c => c.id === fromId);
            if (moved) await selectChat(moved.id);
        }
    } catch (err) {
        console.error('[folders] moveChatToFolder:', err);
        alert('Не удалось переместить чат в папку');
    }
}

async function onFolderDrop(e, node) {
    e.preventDefault();
    const targetFolder = node.dataset.folderId;
    if (!targetFolder) return;
    if (state.dragChatId === null) return;
    const fromId = state.dragChatId;
    state.dragChatId = null;
    if (fromId === targetFolder) return;

    try {
        await folderApi.moveChat(fromId, targetFolder);
        await loadFolders(state.selectedFolderId ?? '');
        if (state.activeChatId === fromId) {
            const moved = state.chats.find(c => c.id === fromId);
            if (moved) await selectChat(moved.id);
        }
    } catch (err) {
        console.error('[folders] moveChatToFolder:', err);
        alert('Не удалось переместить чат в папку');
    }
}
