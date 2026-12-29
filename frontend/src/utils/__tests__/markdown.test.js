import { describe, expect, it } from 'vitest';
import { renderMarkdown, hasMarkdown, escapeHtml } from '../markdown.js';
import { formatBytes, summarizeToolArgs, prettyJson, timeAgo } from '../format.js';

describe('markdown', () => {
  it('рендерит код-блок и инлайн-код', () => {
    const html = renderMarkdown('Текст `inline` и блок:\n```cpp\nint x = 1;\n```');
    expect(html).toContain('<pre><code class="language-cpp">');
    expect(html).toContain('<code>inline</code>');
  });

  it('вырезает скрипты и обработчики событий', () => {
    const html = renderMarkdown('<script>alert(1)</script><img src="x" onerror="alert(1)">' +
      '<a href="javascript:alert(1)">ссылка</a>');
    expect(html).not.toContain('<script');
    expect(html.toLowerCase()).not.toContain('onerror');
    expect(html.toLowerCase()).not.toContain('javascript:');
  });

  it('ссылки открываются в новой вкладке', () => {
    const html = renderMarkdown('[пример](https://example.com)');
    expect(html).toContain('target="_blank"');
    expect(html).toContain('rel="noopener');
  });

  it('hasMarkdown различает обычный текст и разметку', () => {
    expect(hasMarkdown('просто текст')).toBe(false);
    expect(hasMarkdown('# Заголовок')).toBe(true);
    expect(hasMarkdown('```')).toBe(true);
    expect(hasMarkdown('**жирный**')).toBe(true);
  });

  it('escapeHtml экранирует', () => {
    expect(escapeHtml('<b>&"')).toBe('&lt;b&gt;&amp;&quot;');
  });
});

describe('format', () => {
  it('formatBytes', () => {
    expect(formatBytes(512)).toBe('512 Б');
    expect(formatBytes(2048)).toBe('2.0 КБ');
    expect(formatBytes(null)).toBe('—');
  });

  it('summarizeToolArgs берёт первый аргумент', () => {
    expect(summarizeToolArgs('{"path":"src/main.cpp","encoding":"utf8"}')).toBe('src/main.cpp');
    expect(summarizeToolArgs('не json')).toBe('не json');
  });

  it('prettyJson форматирует и обрезает', () => {
    expect(prettyJson('{"a":1}')).toBe('{\n  "a": 1\n}');
    expect(prettyJson('{"a":"xxxxxxxxxx"}', 12)).toContain('…');
  });

  it('timeAgo', () => {
    const now = Date.parse('2026-12-29T12:00:00Z');
    expect(timeAgo('2026-12-29T11:59:50Z', now)).toBe('только что');
    expect(timeAgo('2026-12-29T11:55:00Z', now)).toBe('5 мин назад');
  });
});
