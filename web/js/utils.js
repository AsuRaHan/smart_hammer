// utils.js — чистые хелперы. Никаких импортов и побочных эффектов.

export function scrollToBottom() {
    const el = document.querySelector('#messages');
    if (el) el.scrollTop = el.scrollHeight;
}

export function nowTime() {
    return new Date().toLocaleTimeString('ru-RU', { hour: '2-digit', minute: '2-digit' });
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

export function escapeHTML(str) {
    return str?.replace(/&/g, '&amp;')
                .replace(/</g, '&lt;')
                .replace(/>/g, '&gt;')
                .replace(/"/g, '&quot;')
                .replace(/'/g, '&#039;');
}

export function fileToDataUrl(file) {
    return new Promise((resolve, reject) => {
        const r = new FileReader();
        r.onload = () => resolve(r.result);
        r.onerror = reject;
        r.readAsDataURL(file);
    });
}

// Сжимает картинку на клиенте (до maxSide по большей стороне, jpeg quality).
// Делает base64 намного меньше — экономит место в WebSocket-фрейме.
export async function compressImage(file, maxSide = 1024, quality = 0.85) {
    const bitmap = await createImageBitmap(file);
    try {
        const scale = Math.min(1, maxSide / Math.max(bitmap.width, bitmap.height));
        const w = Math.round(bitmap.width * scale);
        const h = Math.round(bitmap.height * scale);
        const canvas = document.createElement('canvas');
        canvas.width = w; canvas.height = h;
        const ctx = canvas.getContext('2d');
        ctx.drawImage(bitmap, 0, 0, w, h);
        return canvas.toDataURL('image/jpeg', quality);
    } finally {
        bitmap.close?.();
    }
}
