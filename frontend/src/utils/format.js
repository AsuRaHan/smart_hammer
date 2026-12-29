/**
 * Форматирование дат, размеров и строк для UI.
 */

const UNITS = ['Б', 'КБ', 'МБ', 'ГБ'];

/** 1234 → "1.2 КБ"; null/undefined → "—". */
export function formatBytes(bytes) {
  if (bytes === null || bytes === undefined || Number.isNaN(Number(bytes))) return '—';
  let n = Number(bytes);
  if (n < 1) return `${n} Б`;
  let i = 0;
  while (n >= 1024 && i < UNITS.length - 1) {
    n /= 1024;
    i++;
  }
  return `${i === 0 ? n : n.toFixed(1)} ${UNITS[i]}`;
}

/** 123456 → "123 456" (неразрывный пробел). */
export function formatTokens(n) {
  if (n === null || n === undefined || Number.isNaN(Number(n))) return '—';
  return Number(n).toLocaleString('ru-RU');
}

function pad(n) { return String(n).padStart(2, '0'); }

/** "14:05" по локальному времени. */
export function formatTime(iso) {
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return '';
  return `${pad(d.getHours())}:${pad(d.getMinutes())}`;
}

/** "сегодня", "вчера", "12 мар" или "12.03.2025". */
export function formatDay(iso) {
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return '';
  const now = new Date();
  const sameDay = (a, b) =>
    a.getFullYear() === b.getFullYear() && a.getMonth() === b.getMonth() && a.getDate() === b.getDate();
  if (sameDay(d, now)) return 'сегодня';
  const yesterday = new Date(now);
  yesterday.setDate(now.getDate() - 1);
  if (sameDay(d, yesterday)) return 'вчера';
  if (d.getFullYear() === now.getFullYear()) {
    return d.toLocaleDateString('ru-RU', { day: 'numeric', month: 'short' });
  }
  return d.toLocaleDateString('ru-RU');
}

/** Для списка чатов: "14:05" сегодня, иначе "вчера" / "12 мар". */
export function formatChatWhen(iso) {
  const day = formatDay(iso);
  const today = new Date();
  const d = new Date(iso);
  const sameDay =
    !Number.isNaN(d.getTime()) &&
    d.getFullYear() === today.getFullYear() && d.getMonth() === today.getMonth() && d.getDate() === today.getDate();
  return sameDay ? formatTime(iso) : day;
}

/** Обрезает строку до limit символов с многоточием (по символам, не по байтам). */
export function truncate(text, limit = 120) {
  const s = String(text ?? '').replace(/\s+/g, ' ').trim();
  if (s.length <= limit) return s;
  return s.slice(0, Math.max(0, limit - 1)).trimEnd() + '…';
}

/** "только что", "3 мин назад", "2 ч назад"; старше суток — дата. */
export function timeAgo(iso, now = Date.now()) {
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return '';
  const diff = Math.max(0, now - d.getTime());
  const s = Math.floor(diff / 1000);
  if (s < 45) return 'только что';
  const m = Math.floor(s / 60);
  if (m < 60) return `${m} мин назад`;
  const h = Math.floor(m / 60);
  if (h < 24) return `${h} ч назад`;
  return formatDay(iso);
}

/** Красиво печатает JSON-строку; если это не JSON — возвращает как есть. */
export function prettyJson(raw, limit = 2000) {
  if (raw === null || raw === undefined) return '';
  const s = typeof raw === 'string' ? raw : JSON.stringify(raw);
  try {
    const parsed = JSON.parse(s);
    const out = JSON.stringify(parsed, null, 2);
    return out.length > limit ? out.slice(0, limit) + '\n…' : out;
  } catch (_) {
    return s.length > limit ? s.slice(0, limit) + '…' : s;
  }
}

/** Короткая подпись аргументов инструмента для заголовка блока: read_file → "src/main.cpp". */
export function summarizeToolArgs(raw, limit = 80) {
  try {
    const obj = typeof raw === 'string' ? JSON.parse(raw) : raw;
    if (!obj || typeof obj !== 'object') return truncate(String(raw), limit);
    const firstKey = Object.keys(obj)[0];
    if (!firstKey) return '';
    const v = typeof obj[firstKey] === 'string' ? obj[firstKey] : JSON.stringify(obj[firstKey]);
    return truncate(v, limit);
  } catch (_) {
    return truncate(String(raw ?? ''), limit);
  }
}

/** uid для локальных сущностей (сообщения, вложения). */
let seq = 0;
export function uid(prefix = 'id') {
  seq = (seq + 1) % 1e6;
  return `${prefix}-${Date.now().toString(36)}-${seq.toString(36)}`;
}
