// composer.js — ввод, картинки, отправка.
import {
    state, inputEl, sendBtn, dropzone, fileInput, composerAttachEl,
} from './store.js';
import { compressImage } from './utils.js';
import { appendUserMessage, appendError, abortAssistantTurn } from './messages.js';

export function autoResize() {
    inputEl.style.height = 'auto';
    inputEl.style.height = Math.min(inputEl.scrollHeight, 200) + 'px';
}

export function updateSendState() {
    const hasContent = inputEl.value.trim().length > 0 || state.pendingImages.length > 0;
    sendBtn.disabled = !hasContent
        || !state.ws || state.ws.readyState !== WebSocket.OPEN
        || !state.activeChatId;
}

export function submitMessage() {
    if (sendBtn.disabled) return;
    sendChat(inputEl.value);
    inputEl.value = '';
    autoResize();
    updateSendState();
    inputEl.focus();
}

export function sendChat(text) {
    const trimmed = String(text ?? '').trim();
    const hasImages = state.pendingImages.length > 0;
    if ((!trimmed && !hasImages) || !state.activeChatId) return;

    if (!state.ws || state.ws.readyState !== WebSocket.OPEN) {
        appendError('Нет соединения с сервером.');
        return;
    }

    // Если предыдущий ход ещё «жив» — закрываем (в норме такого не бывает).
    abortAssistantTurn();

    // Оптимистично рисуем user-пузырь.
    appendUserMessage({ text: trimmed, images: state.pendingImages });
    state.activeMessages.push({
        role: 'user', content: trimmed, images: state.pendingImages,
    });

    state.ws.send(JSON.stringify({
        type: 'chat',
        payload: {
            chatId: state.activeChatId,
            text:   trimmed,
            images: state.pendingImages,   // массив data-URL
        },
    }));

    state.pendingImages = [];
    renderPreviews();
    autoResize();
    updateSendState();
    inputEl.focus();
}

// ---------- Картинки ----------

const MAX_COUNT = 6;
const LIMIT_PER = 3 * 1024 * 1024;

export async function handleFiles(files) {
    if (!files?.length) return;
    const urls = [];
    for (const f of files) {
        if (!f || !f.type.startsWith('image/')) continue;
        if (f.size > LIMIT_PER) {
            appendError(`«${f.name}» слишком большая (> ${Math.round(LIMIT_PER / 1024)} КБ).`);
            continue;
        }
        try {
            const url = await compressImage(f, 1024, 0.85);
            if (url) urls.push(url);
        } catch (err) {
            appendError(`Не удалось обработать «${f.name}»: ${err?.message || err}`);
        }
        if (urls.length + state.pendingImages.length >= MAX_COUNT) break;
    }
    if (!urls.length) return;
    state.pendingImages.push(...urls);
    renderPreviews();
    updateSendState();
}

export function renderPreviews() {
    composerAttachEl.innerHTML = '';
    state.pendingImages.forEach((url, i) => {
        const box = document.createElement('div');
        box.className = 'attachment';
        const img = document.createElement('img');
        img.alt = 'картинка';
        img.loading = 'lazy';
        img.src = url;
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'attachment__remove';
        btn.title = 'Удалить';
        btn.textContent = '×';
        btn.addEventListener('click', () => removeImage(i));
        box.append(img, btn);
        composerAttachEl.appendChild(box);
    });
    dropzone.style.display = state.pendingImages.length ? '' : 'none';
}

export function removeImage(i) {
    if (i < 0 || i >= state.pendingImages.length) return;
    state.pendingImages.splice(i, 1);
    renderPreviews();
    updateSendState();
}

export function bindImageHandlers() {
    fileInput.addEventListener('change', () => {
        handleFiles(fileInput.files);
        fileInput.value = '';
    });
    dropzone.addEventListener('click', () => fileInput.click());

    dropzone.addEventListener('dragover', e => {
        e.preventDefault();
        dropzone.classList.add('dragover');
    });
    dropzone.addEventListener('dragleave', () => dropzone.classList.remove('dragover'));
    dropzone.addEventListener('drop', e => {
        e.preventDefault();
        dropzone.classList.remove('dragover');
        if (e.dataTransfer?.files.length) handleFiles(e.dataTransfer.files);
    });

    // Paste (Ctrl/Cmd+V). Если в буфере текст — не мешаем обычной вставке.
    document.addEventListener('paste', e => {
        const items = Array.from(e.clipboardData?.items ?? []);
        if (items.some(i => i.type.startsWith('text/'))) return;

        const files = items
            .filter(i => i.type.startsWith('image/'))
            .map(i => i.getAsFile())
            .filter(Boolean);
        if (!files.length) return;

        e.preventDefault();
        handleFiles(files);
    });

    // Глобальный drop в окно — чтобы не открывался файл браузером.
    window.addEventListener('dragover', e => e.preventDefault());
    window.addEventListener('drop', e => {
        e.preventDefault();
        if (e.dataTransfer?.files.length) handleFiles(e.dataTransfer.files);
    });
}