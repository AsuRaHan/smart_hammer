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
    const url = path.startsWith('/') ? path : '/' + path;
    // console.log('[api] →', method, url, body !== undefined ? JSON.stringify(body) : '');
    const r = await fetch(url, opts);
    // console.log('[api] ←', method, url, 'status =', r.status, 'content-type =', r.headers.get('content-type'));
    if (!r.ok) throw new Error(`${method} ${url} → ${r.status}`);
    const ct = r.headers.get('content-type') ?? '';
    let json;
    try { json = ct.includes('application/json') ? await r.json() : await r.text(); }
    catch (e) { json = { _raw: await r.text().catch(() => ''), _parseError: String(e) }; }
    // console.log('[api] ← parsed:', JSON.stringify(json).slice(0, 500));
    return json;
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

// Ресайзит изображение прямо из data-URL через Image+canvas (надёжно на Windows,
// не зависит от createImageBitmap/Blob, которые падают на Win32 для больших PNG).
export async function resizeImage(src, maxSide = 1024) {
    return new Promise((resolve, reject) => {
        if (!src || typeof src !== 'string' || !src.startsWith('data:image')) {
            return reject(new Error('invalid image data'));
        }
        const img = new Image();
        img.onerror = () => reject(new Error('could not decode the image'));
        img.onload = () => {
            let width = img.width;
            let height = img.height;
            if (maxSide && Math.max(width, height) > maxSide) {
                const scale = maxSide / Math.max(width, height);
                width = Math.round(width * scale);
                height = Math.round(height * scale);
            }
            try {
                const canvas = document.createElement('canvas');
                canvas.width = width; canvas.height = height;
                // willReadFrequently: true — будем считывать пиксели (JPEG-кодирование)
                canvas.getContext('2d', { willReadFrequently: true }).drawImage(img, 0, 0, width, height);
                resolve(canvas.toDataURL('image/jpeg', 0.85));
            } catch (e) {
                reject(e || new Error('canvas resize failed'));
            }
        };
        img.src = src; // ← сразу data-URL, без Blob — обходим баги декодирования на Windows
    });
}