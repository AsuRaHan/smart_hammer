/**
 * Рендер Markdown в безопасный HTML (marked + DOMPurify).
 *
 * Ответы модели приходят обычным текстом с разметкой Markdown; в чате важно
 * корректно показывать код-блоки, списки и таблицы даже «на лету», пока ответ
 * ещё стримится (незакрытый ``` рендерится как код-блок до закрытия).
 *
 * Внешние ссылки открываются в новой вкладке с rel="noopener".
 */
import { marked } from 'marked';
import DOMPurify from 'dompurify';

marked.setOptions({
  gfm: true,
  breaks: true,
});

// Разрешаем только то, что действительно нужно в ответах модели.
const ALLOWED_TAGS = [
  'a', 'abbr', 'b', 'blockquote', 'br', 'caption', 'code', 'dd', 'del', 'details', 'div',
  'dl', 'dt', 'em', 'figcaption', 'figure', 'h1', 'h2', 'h3', 'h4', 'h5', 'h6', 'hr', 'i',
  'img', 'ins', 'kbd', 'li', 'mark', 'ol', 'p', 'pre', 'q', 's', 'samp', 'small', 'span',
  'strike', 'strong', 'sub', 'summary', 'sup', 'table', 'tbody', 'td', 'tfoot', 'th',
  'thead', 'tr', 'ul',
];

let hooksInstalled = false;
function ensureHooks() {
  if (hooksInstalled) return;
  hooksInstalled = true;
  // Ссылки: только http/https/mailto, в новой вкладке.
  DOMPurify.addHook('afterSanitizeAttributes', (node) => {
    if (node.tagName === 'A') {
      node.setAttribute('target', '_blank');
      node.setAttribute('rel', 'noopener noreferrer nofollow');
    }
    if (node.tagName === 'IMG') {
      node.setAttribute('loading', 'lazy');
      node.setAttribute('referrerpolicy', 'no-referrer');
    }
  });
}

/**
 * Markdown → очищенный HTML.
 * @param {string} text
 * @returns {string}
 */
export function renderMarkdown(text) {
  if (!text) return '';
  ensureHooks();
  let html = '';
  try {
    html = marked.parse(text);
  } catch (_) {
    html = escapeHtml(text);
  }
  try {
    return DOMPurify.sanitize(html, {
      ALLOWED_TAGS,
      ALLOWED_ATTR: ['href', 'src', 'alt', 'title', 'class', 'id', 'align', 'colspan', 'rowspan', 'start', 'open', 'target', 'rel', 'loading', 'referrerpolicy', 'datetime'],
      ALLOW_DATA_ATTR: false,
      ALLOWED_URI_REGEXP: /^(?:(?:https?|mailto):|[^a-z]|[a-z+.\-]+(?:[^a-z+.\-:]|$))/i,
      FORBID_TAGS: ['style', 'script', 'iframe', 'form', 'input', 'button', 'textarea', 'select', 'object', 'embed'],
    });
  } catch (_) {
    return escapeHtml(text);
  }
}

/** Текст без HTML (для атрибутов title/alt). */
export function escapeHtml(text) {
  return String(text ?? '')
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

/** true, если в тексте есть хоть какая-то Markdown-разметка (иначе рисуем как текст). */
export function hasMarkdown(text) {
  if (!text) return false;
  return /(```|`[^`]+`|^\s{0,3}#{1,6}\s|^\s*[-*+]\s|^\s*\d+\.\s|\*\*[^*]+\*\*|__[^_]+__|\[[^\]]+\]\([^)]+\)|^\s*>\s)/m.test(text);
}
