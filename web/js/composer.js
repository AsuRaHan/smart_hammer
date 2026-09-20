// composer.js — «вход»: композер, приём/сжатие картинок, отправка, welcome-чипсы.
// Зависит от store (state + узлы), utils (сжатие) и render (отрисовка пузырей/превью).
import { $, state, inputEl, sendBtn, messagesEl } from './store.js';
import { compressImage } from './utils.js';
import { appendMessage, renderPreviews, logImages } from './render.js';

// Текстовая подсказка textarea (авто-ресайз держит высоту до максимума).
export function autoResize() {
    inputEl.style.height = 'auto';
    inputEl.style.height = Math.min(inputEl.scrollHeight, 200) + 'px';
}

// Состояние кнопки «Отправить»: активен контент и открыто соединение и есть чат.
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
    const trimmed = text.trim();
    if (!trimmed || !state.activeChatId) return;

    if (!state.ws || state.ws.readyState !== WebSocket.OPEN) {
        appendMessage({ role: 'error', text: 'Нет соединения с сервером.' });
        return;
    }

    appendMessage({ role: 'user', text: trimmed, images: state.pendingImages });
    state.activeMessages.push({ role: 'user', content: trimmed, images: state.pendingImages });

    // Картинки шлём как data-URL (сохранение на диск и отправка модели — на бэкенде, шаги 2-4).
    logImages('отправлено');
    state.ws.send(JSON.stringify({
        type: 'chat',
        payload: {
            chatId: state.activeChatId,
            text: trimmed,
            images: state.pendingImages,   // массив data-URL
        },
    }));

    // Картинки после отправки уже не нужны — текст переиспользуем, превью очистим.
    state.pendingImages = [];
    renderPreviews();
    autoResize();
    updateSendState();
    inputEl.focus();
}

// Приём картинок из FileInput / drag&drop. Хранит уже сжатые data-URL.
export async function handleFiles(files) {
    if (!files || files.length === 0) return;
    const MAX_COUNT = 6;
    const LIMIT_PER = 3 * 1024 * 1024;   // 3 МБ на файл (base64 раздувает в 1.33×)

    const urls = [];
    for (const f of files) {
        if (!f || !f.type.startsWith('image/')) continue;
        if (f.size > LIMIT_PER) {
            appendMessage({ role: 'error', text: `«${f.name}» слишком большая (> ${Math.round(LIMIT_PER / 1024)} КБ). Сожмите её.` });
            continue;
        }
        try {
            const url = await compressImage(f, 1024, 0.85);
            if (url) urls.push(url);
        } catch (err) {
            appendMessage({ role: 'error', text: `Не удалось обработать «${f.name}»: ${err?.message || err}` });
        }
        if (urls.length >= MAX_COUNT) break;
    }
    if (urls.length === 0) return;
    state.pendingImages.push(...urls);
    renderPreviews();
    updateSendState();
    logImages(`добавлено ${urls.length} шт.`);
}

// Привязка всех способов приёма картинок: file input, paste, drag&drop.
export function bindImageHandlers() {
    const fileInput = $('#file-input');
    const dz        = dropzone;
    if (!fileInput) return;

    // 1) Выбор файлов через input (клик по дропзоне открывает диалог).
    fileInput.addEventListener('change', () => {
        handleFiles(fileInput.files);
        fileInput.value = '';   // очищаем, чтобы можно было выбрать тот же файл снова
    });
    dz.addEventListener('click', () => fileInput.click());

    // 2) Drag & drop в зону.
    dz.addEventListener('dragover', e => { e.preventDefault(); dz.classList.add('dragover'); });
    dz.addEventListener('dragleave', () => dz.classList.remove('dragover'));
    dz.addEventListener('drop', e => {
        e.preventDefault();
        dz.classList.remove('dragover');
        if (e.dataTransfer && e.dataTransfer.files.length) handleFiles(e.dataTransfer.files);
    });

    // 3) Paste (Ctrl/Cmd+V) — ловим на document, чтобы работало и вне composer.
    document.addEventListener('paste', async e => {
        const items = e.clipboardData && e.clipboardData.items ? Array.from(e.clipboardData.items) : [];
        if (items.length === 0) return;
        // Есть текстовый item — не блокируем вставку, Ctrl+V работает как обычно.
        for (const item of items) {
            const type = item.type || '';
            if (type.startsWith('text/')) return;
        }
        e.preventDefault();
        const MAX_COUNT = 6, LIMIT_PER = 3 * 1024 * 1024;
        const urls = [];
        for (const item of items) {
            if (!item || !item.type.startsWith('image/')) continue;
            const f = item.getAsFile();
            if (!f || f.size > LIMIT_PER) continue;
            try { const url = await compressImage(f, 1024, 0.85); if (url) urls.push(url); } catch {}
        }
        if (urls.length === 0) return;
        state.pendingImages.push(...urls);
        renderPreviews();
        updateSendState();
        logImages('вставлено из буфера');
    });

    // 4) Fallback: drag&drop прямо в composer (если зона сейчас скрыта).
    window.addEventListener('dragover', e => { e.preventDefault(); });
    window.addEventListener('drop', e => {
        e.preventDefault();
        if (e.dataTransfer && e.dataTransfer.files.length) handleFiles(e.dataTransfer.files);
    });
}

export function showWelcome() {
    messagesEl.innerHTML = `
        <div class="welcome">
            <div class="welcome__logo">S</div>
            <h1>Привет, я SHam</h1>
            <p>Ваш AI-агент. Задайте вопрос или начните с подсказки.</p>
            <div class="welcome__chips">
                <button class="chip">Что ты умеешь?</button>
                <button class="chip">Покажи состояние системы</button>
                <button class="chip">Составь план на день</button>
            </div>
        </div>
    `;
    bindChips();
}

// Bind chips (welcome-кнопки) — подтягивают текст в input.
export function bindChips() {
    document.querySelectorAll('.chip').forEach(btn => btn.addEventListener('click', () => {
        inputEl.value = btn.textContent;
        autoResize(); updateSendState(); inputEl.focus();
    }));
}
