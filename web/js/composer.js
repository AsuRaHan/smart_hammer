// composer.js — ввод, картинки, отправка.
import {
    state, inputEl, sendBtn, dropzone, fileInput, composerAttachEl,
} from './store.js';
import { resizeImage, toDataUrl } from './utils.js';
import { appendUserMessage, appendError, abortAssistantTurn } from './messages.js';

export function autoResize() {
    inputEl.style.height = 'auto';
    inputEl.style.height = Math.min(inputEl.scrollHeight, 200) + 'px';
}

export function updateSendState() {
    if (!inputEl) return;
    const hasContent = inputEl.value.trim().length > 0 || state.pendingImages.length > 0;
    sendBtn.disabled = !hasContent
        || !state.ws || state.ws.readyState !== WebSocket.OPEN
        || !state.activeChatId;
}

// visionEnabled синхронизируется с llm.vision в config.json.
// Если false — прикрепление картинок заблокировано: UI скрыта, файлы игнорируются.
export function isVisionEnabled() {
    return Boolean(state.visionEnabled === undefined ? true : state.visionEnabled);
}

// Синхронизирует видимость UI-элементов режима картинок с state.visionEnabled.
// Вызывается при изменении vision в настройках и при загрузке конфига.
export function syncVisionUI() {
    const dropzoneEl = document.getElementById('dropzone');
    const fileInputEl = document.getElementById('file-input');
    const visible = isVisionEnabled();
    if (dropzoneEl) dropzoneEl.style.display = visible ? '' : 'none';
    if (fileInputEl) fileInputEl.style.display = visible ? '' : 'none';
    // При отключении vision очищаем pendingImages, чтобы не отправлять старые картинки.
    if (!visible && state.pendingImages.length > 0) {
        state.pendingImages = [];
        renderPreviews();
        updateSendState();
    }
}

// --- UI-стATE для карточек прикреплённых файлов ---------------------------
// (превью и кнопки «Сжать»/«Удалить») — только если виден режим картинок.
export function renderPreviews() {
    composerAttachEl.innerHTML = '';
    if (!isVisionEnabled()) return;
    state.pendingImages.forEach((url, i) => {
        const box = document.createElement('div');
        box.className = 'attachment';
        const img = document.createElement('img');
        img.alt = 'картинка';
        img.loading = 'lazy';
        img.src = url;
        // Кнопка «Сжать» — сжимает картинку по требованию пользователя.
        const squashBtn = document.createElement('button');
        squashBtn.type = 'button';
        squashBtn.className = 'attachment__squash';
        squashBtn.title = 'Сжать (уменьшить размер перед отправкой)';
        squashBtn.textContent = '⤓';
        const removeBtn = document.createElement('button');
        removeBtn.type = 'button';
        removeBtn.className = 'attachment__remove';
        removeBtn.title = 'Удалить';
        removeBtn.textContent = '×';
        squashBtn.addEventListener('click', () => compressImageOnAttachment(i));
        removeBtn.addEventListener('click', () => removeImage(i));
        box.append(img, squashBtn, removeBtn);
        composerAttachEl.appendChild(box);
    });
    if (isVisionEnabled()) dropzone.style.display = state.pendingImages.length ? '' : 'none';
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

// Кнопка «Стоп» — прерываем визуальный ход и шлём сигнал серверу.
export function sendStop() {
    console.log('[UI] Нажата кнопка Стоп');
    // Локально закрываем поток, если он уже рисуется.
    abortAssistantTurn();
    if (!state.ws || state.ws.readyState !== WebSocket.OPEN) return;

    const chatId = state.activeChatId;
    if (!chatId) return;

    state.ws.send(JSON.stringify({
        type: 'stop',
        payload: { chatId },
    }));
}

const MAX_COUNT = 6;

// Размер base64-части data-URL (без префикса). Для справки при сжатии по кнопке.
function dataSizeOf(url) {
    const m = /^data:([^;,]+);base64,([\s\S]*)$/.exec(String(url));
    return m ? byteLength(m[2], 'utf8') : 0;
}

export async function handleFiles(files) {
    // Если vision отключено — прикрепление картинок заблокировано.
    if (!isVisionEnabled()) return;
    if (!files?.length) return;
    const urls = [];
    for (const f of files) {
        if (!f || !f.type.startsWith('image/')) continue;

        let url = '';
        try {
            // Картинки отправляются «как есть» — без автоматического сжатия.
            // Сжимать можно только вручную, нажав кнопку «Сжать» у конкретной картинки.
            url = await toDataUrl(f);
        } catch (err) {
            appendError(`Не удалось обработать «${f.name}»: ${err?.message || err}`);
            continue;
        }
        if (!url) continue;

        urls.push(url);
        if (urls.length + state.pendingImages.length >= MAX_COUNT) break;
    }
    if (!urls.length) return;
    state.pendingImages.push(...urls);
    renderPreviews();
    updateSendState();
}

// Обновляет превью (если ещё не отправлено) И уже отображённые в чате картинки,
// стоящие на позиции i. Пузыри пользователя рисуют src из pendingImages на момент отправки,
// поэтому при сжатии после отправки нужно править и DOM-картинки в ленте.
function updateAttachment(i, newUrl) {
    if (i >= 0 && i < state.pendingImages.length) state.pendingImages[i] = newUrl;
    const imgs = Array.from(document.querySelectorAll('.msg__attachments img'));
    for (const [idx, el] of imgs.entries()) if (idx === i) el.src = newUrl;
}

// Ручное сжатие конкретной картинки по кнопке «Сжать».
export async function compressImageOnAttachment(i) {
    const n = state.pendingImages.length;
    if (i < 0 || i >= n) return;

    // Имя файла из data-URL (если это был файл, а не удалённое изображение).
    const nameMatch = /name=([^&]*)$/.exec(state.pendingImages[i]);
    const fname = decodeURIComponent(nameMatch ? nameMatch[1] : 'картинка');

    try {
        // resizeImage работает прямо из data-URL (надёжно на Windows), без Blob/createImageBitmap.
        const dataUrl = await resizeImage(state.pendingImages[i]);
        updateAttachment(i, dataUrl); // ← обновляем и превью, и пузыри в чате
        renderPreviews();                     // ← перерисуем карточку, если это ещё не отправлено
    } catch (err) {
        appendError(`Не удалось сжать «${fname}»: ${err?.message || err}`);
    }
}

export function removeImage(i) {
    if (i < 0 || i >= state.pendingImages.length) return;
    state.pendingImages.splice(i, 1);
    renderPreviews();
    updateSendState();
}

export function bindImageHandlers() {
    // Если vision отключено — прикрепление картинок заблокировано.
    if (!isVisionEnabled()) {
        fileInput.style.display = 'none';
        dropzone.style.display = 'none';
        return;
    }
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