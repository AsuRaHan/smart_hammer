// markdown.js — рендер markdown с санитизацией.
// Зависит только от глобалов marked/DOMPurify (подключены в index.html).

const M = window.marked;
const P = window.DOMPurify;

if (M?.setOptions) {
    M.setOptions({
        gfm: true,
        breaks: true,           // \n → <br>, иначе агентские ответы слипаются
    });
}

export function renderMarkdown(text) {
    const src = String(text ?? '');
    if (!src) return '';

    let html;
    try {
        html = M ? M.parse(src) : escapeHTML(src).replace(/\n/g, '<br>');
    } catch (e) {
        console.error('[markdown] parse failed:', e);
        html = escapeHTML(src).replace(/\n/g, '<br>');
    }

    return P ? P.sanitize(html, { USE_PROFILES: { html: true } }) : html;
}

function escapeHTML(s) {
    return s.replace(/&/g, '&amp;')
            .replace(/</g, '&lt;')
            .replace(/>/g, '&gt;')
            .replace(/"/g, '&quot;')
            .replace(/'/g, '&#039;');
}