// render.js — слёт сообщений: превращаем state.messages / WS-дельта в DOM.
// Зависит только от store (state + узлы) и utils (время/текст/прокрутка).
import { state, messagesEl, composerAttachments, dropzone } from './store.js';
import { nowTime, escapeHTML, pinToBottom } from './utils.js';
import { showWelcome } from './composer.js';

export function ensureInner() {
    let inner = messagesEl.querySelector('.messages__inner');
    if (!inner) {
        inner = document.createElement('div');
        inner.className = 'messages__inner';
        messagesEl.appendChild(inner);
    }
    return inner;
}

// Превью превью (bubble пользователя) с картинками.
export function appendUserImages(images) {
    if (!images || images.length === 0) return;
    const inner = ensureInner();
    const wrap = document.createElement('div');
    wrap.className = 'msg__attachments';
    images.forEach((url) => {
        const img = document.createElement('img');
        img.className = 'msg__image';
        img.alt = 'картинка';
        img.loading = 'lazy';
        img.src = url;
        img.addEventListener('click', () => window.open(url, '_blank'));
        wrap.appendChild(img);
    });
    inner.appendChild(wrap);
    pinToBottom();
}

export function appendMessage({ role, text, images, attachments, streaming = false } = {}) {
    console.debug(text);
    const w = messagesEl.querySelector('.welcome');
    if (w) w.remove();

    const inner = ensureInner();
    const el = document.createElement('div');
    el.className = `msg msg--${role}`;
    const avatarChar = role === 'user' ? 'Я' : role === 'error' ? '!' : 'S';
    const authorName = role === 'user' ? 'Вы' : role === 'error' ? 'Ошибка' : 'SHam';
    el.innerHTML = `
        <div class="msg__avatar">${avatarChar}</div>
        <div class="msg__body">
            <div class="msg__head">
                <span class="msg__author"></span>
                <span class="msg__time"></span>
            </div>
            <div class="msg__text"></div>
        </div>
    `;
    el.querySelector('.msg__author').textContent = authorName;
    el.querySelector('.msg__time').textContent   = nowTime();
    // Для image-only сообщения не показываем "заглушку" — показываем картинки.
    const emptyHint = text ?? '';
    // Ответ — как есть (сырой текст), без markdown-блоков «CODE / LOGS».
    el.querySelector('.msg__text').textContent = emptyHint;
    appendUserImages(images);       // текущие картинки (data-URL)
    appendUserImages(attachments);  // картинки из истории (paths /uploads/...)
    inner.appendChild(el);
    pinToBottom(el);
    return el;
}

// Лента превью выбранных картинок в composer (из data-URL).
export function renderPreviews() {
    const wrap = composerAttachments;
    if (!wrap) return;
    wrap.innerHTML = '';
    state.pendingImages.forEach((url, i) => {
        const box = document.createElement('div');
        box.className = 'attachment';
        box.dataset.index = i;
        const img = document.createElement('img');
        img.alt = 'картинка';
        img.loading = 'lazy';
        img.src = url;
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'attachment__remove';
        btn.title = 'Удалить';
        btn.textContent = '×';   // символ ×
        btn.addEventListener('click', () => removeImage(i));
        box.appendChild(img);
        box.appendChild(btn);
        wrap.appendChild(box);
    });
    // Показываем/скрываем drag&drop-зону в зависимости от наличия картинок.
    const dz = dropzone;
    if (dz) dz.style.display = state.pendingImages.length ? '' : 'none';
}

// Убирает одну картинку из pendingImages и перерисовывает превью.
export function removeImage(index) {
    if (index < 0 || index >= state.pendingImages.length) return;
    state.pendingImages.splice(index, 1);
    renderPreviews();
}

// Лог размера изображений, которые сейчас "лежат" в потоке данных (data-URL).
export function logImages(label) {
    const b64Chars = state.pendingImages.reduce((a, u) => a + u.length, 0);
    console.log(`[images] ${label}: ${state.pendingImages.length} шт., WS-данных ${(b64Chars / 1024).toFixed(1)} КБ`);
}

export function renderMarkdown(text) {
    if (!text) return '';

    let markdownHtml;
    try {
        // Используем библиотеку marked для генерации HTML
        markdownHtml = marked.parse(text);
    } catch (parseError) {
        const errText = (parseError?.message || parseError || 'markdown').toString();
        console.error('[renderMarkdown] marked.parse() упал:', errText);
        markdownHtml = escapeHTML(text);
    }

    const rawHtml = escapeHTML(text); // Сырой (неотформатированный) текст

    const wrapper = document.createElement('div');
    wrapper.className = 'flex flex-col md:flex-row gap-3 w-full';
    wrapper.innerHTML = `
        <div class="flex-grow min-w-0 markdown-col">${markdownHtml}</div>
        
    `;

    const tempDiv = document.createElement('div');
    tempDiv.innerHTML = wrapper.innerHTML;

    const preBlocks = tempDiv.querySelectorAll('pre');
    preBlocks.forEach((pre) => {
        const codeElement = pre.querySelector('code');
        const cleanCode = codeElement ? codeElement.innerText : pre.innerText;

        const preBox = document.createElement('div');
        preBox.className = 'relative my-3 rounded-lg overflow-hidden border border-gray-700 bg-gray-950 font-mono text-sm';
        
        preBox.innerHTML = `
            <div class="flex items-center justify-between px-4 py-1.5 bg-gray-900 text-xs text-gray-400 border-b border-gray-800">
                <span>CODE / LOGS</span>
                <button onclick="navigator.clipboard.writeText(this.parentElement.nextElementSibling.innerText); this.textContent='Скопировано!'; setTimeout(()=>this.textContent='Копировать', 2000)" class="hover:text-white transition-colors cursor-pointer">Копировать</button>
            </div>
            <pre class="p-4 overflow-x-auto text-gray-200"><code class="whitespace-pre">${cleanCode}</code></pre>
        `;
        
        pre.parentNode.replaceChild(preBox, pre);
    });

    return tempDiv.innerHTML;
}

export function renderMessages(messages, options = {}) {
    messagesEl.innerHTML = '';
    state.streamingMsg = null;
    state.streamingText = '';
    if (!messages || messages.length === 0) {
        // Показать welcome по умолчанию — вызыватели сами решают через options.
        if (options.showWelcome !== false) showWelcome();
        return;
    }
    ensureInner();
    for (const m of messages) {
        appendMessage({
            role: m.role === 'assistant' ? 'assistant' : 'user',
            text: m.content,
            attachments: m.attachments,
        });
    }
}
