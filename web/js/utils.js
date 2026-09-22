// utils.js — чистые хелперы. Никаких импортов, никаких side-effect'ов.

// ---- Sticky-скролл: прилипаем к низу, пока пользователь не отлип сам ----
let _sticky = true;

export function isSticky()      { return _sticky; }
export function setSticky(v)    { _sticky = !!v; }

// Порог в пикселях: «почти внизу» считаем низом.
// 60px — комфортно: работает и на тач-скролле, и на инерционном.
export const SCROLL_THRESHOLD = 60;

export function pinToBottom(el, { force = false } = {}) {
    if (!force && !_sticky) return;         // ← пользователь ушёл читать — не дёргаем
    const c = document.querySelector('#messages');
    if (!c) return;
    if (!el) { c.scrollTop = c.scrollHeight; return; }

    const r  = el.getBoundingClientRect();
    const cr = c.getBoundingClientRect();
    const gap = r.bottom - cr.bottom;
    if (gap > 0)       c.scrollTop += gap;
    else if (gap < -1) c.scrollTop -= (-gap) - 1;
}

export function nowTime() {
    return new Date().toLocaleTimeString('ru-RU', { hour: '2-digit', minute: '2-digit' });
}

// Экранирует HTML-специальные символы, чтобы текст из инструментов/тулов
// (результаты, аргументы) не интерпретировался как разметка страницы.
export function escapeHTML(str) {
    if (str == null) return '';
    return String(str)
        .replace(/&/g, '&amp;')
        .replace(/</g, '&lt;')
        .replace(/>/g, '&gt;')
        .replace(/"/g, '&quot;')
        .replace(/'/g, '&#39;');
}

export function formatSub(iso) {
    if (!iso) return '';
    const d = new Date(iso);
    if (isNaN(d)) return '';
    const now = new Date();
    if (d.toDateString() === now.toDateString())
        return d.toLocaleTimeString('ru-RU', { hour: '2-digit', minute: '2-digit' });
    return d.toLocaleDateString('ru-RU', { day: '2-digit', month: 'short' });
}

export async function api(method, path, body) {
    const opts = { method, headers: {} };
    if (body !== undefined) {
        opts.headers['Content-Type'] = 'application/json';
        opts.body = JSON.stringify(body);
    }
    const r = await fetch(path, opts);
    if (!r.ok) throw new Error(`${method} ${path} → ${r.status}`);
    const ct = r.headers.get('content-type') ?? '';
    return ct.includes('application/json') ? r.json() : r.text();
}

// Чтение файла как data-URL без потери качества (FileReader → base64 «как есть»).
export function toDataUrl(file) {
    return new Promise((resolve, reject) => {
        const reader = new FileReader();
        reader.onload = () => resolve(reader.result);
        reader.onerror = () => reject(reader.error || new Error('read error'));
        reader.readAsDataURL(file);
    });
}

// Сжимаем картинку в браузере: maxSide по большей стороне, jpeg с quality.
export async function compressImage(file, maxSide = 1024, quality = 0.85) {
    const bitmap = await createImageBitmap(file);
    try {
        const scale = Math.min(1, maxSide / Math.max(bitmap.width, bitmap.height));
        const w = Math.round(bitmap.width  * scale);
        const h = Math.round(bitmap.height * scale);
        const canvas = document.createElement('canvas');
        canvas.width = w; canvas.height = h;
        canvas.getContext('2d').drawImage(bitmap, 0, 0, w, h);
        return canvas.toDataURL('image/jpeg', quality);
    } finally {
        bitmap.close?.();
    }
}