import { describe, expect, it } from 'vitest';
import {
  appendDelta, abortStreaming, addToolCall, completeToolCall, finalizeTurn,
  fromBackendMessages, pushError, requestApproval, resolveApproval, userTurn,
} from '../chatStream.js';

/** Простейший «живой» ход: старт → размышление → текст. */
function liveTurn() {
  const turns = [];
  appendDelta(turns, { kind: 'reasoning', text: 'Думаю…' });
  appendDelta(turns, { kind: 'content', text: 'Привет' });
  return turns;
}

describe('chatStream — живой ход', () => {
  it('накапливает дельты одного типа в одну часть', () => {
    const turns = liveTurn();
    appendDelta(turns, { kind: 'content', text: ', мир' });
    expect(turns).toHaveLength(1);
    expect(turns[0].role).toBe('assistant');
    expect(turns[0].streaming).toBe(true);
    expect(turns[0].parts.map((p) => p.type)).toEqual(['reasoning', 'content']);
    expect(turns[0].parts[1].text).toBe('Привет, мир');
  });

  it('пустая дельта (сигнал «начал») создаёт пустой ход с индикатором', () => {
    const turns = [];
    appendDelta(turns, { kind: 'content', text: '' });
    expect(turns).toHaveLength(1);
    expect(turns[0].parts).toHaveLength(1);
    expect(turns[0].parts[0].text).toBe('');
  });

  it('финальное сообщение завершает ход и подменяет текст последней content-части', () => {
    const turns = liveTurn();
    const done = finalizeTurn(turns, { text: 'Привет, мир!', reasoning: 'Думаю…' });
    expect(done.streaming).toBe(false);
    expect(done.parts[0].text).toBe('Думаю…');          // reasoning из стрима сохранён
    expect(done.parts[1].text).toBe('Привет, мир!');    // финальный текст целиком
    // Пустые части убираются
    expect(done.parts.every((p) => p.type !== 'content' || p.text.trim())).toBe(true);
  });

  it('финал без стрима добавляет готовый ход (переподключение)', () => {
    const turns = [];
    finalizeTurn(turns, { text: 'Ответ', reasoning: 'Мысли' });
    expect(turns).toHaveLength(1);
    expect(turns[0].streaming).toBe(false);
    expect(turns[0].parts.map((p) => p.type)).toEqual(['reasoning', 'content']);
  });

  it('обрыв соединения снимает стрим и помечает ход', () => {
    const turns = liveTurn();
    const t = abortStreaming(turns);
    expect(t.streaming).toBe(false);
    expect(t.aborted).toBe(true);
    // Пустой живой ход удаляется целиком
    const empty = [];
    appendDelta(empty, { kind: 'content', text: '' });
    abortStreaming(empty);
    expect(empty).toHaveLength(0);
  });
});

describe('chatStream — инструменты и подтверждения', () => {
  it('вызов и результат инструмента', () => {
    const turns = [];
    addToolCall(turns, { callId: 'c1', name: 'read_file', arguments: '{"path":"a.txt"}' });
    expect(turns[0].parts[0]).toMatchObject({ type: 'tool', name: 'read_file', status: 'running', callId: 'c1' });
    completeToolCall(turns, { callId: 'c1', result: 'содержимое' });
    expect(turns[0].parts[0]).toMatchObject({ status: 'done', result: 'содержимое', isError: false });
    completeToolCall(turns, { callId: 'c1', result: 'fail', isError: true });
    expect(turns[0].parts[0].isError).toBe(true);
  });

  it('запрос подтверждения и отказ закрывают инструмент', () => {
    const turns = [];
    addToolCall(turns, { callId: 'c2', name: 'run_command', arguments: '{"cmd":"rm -rf /tmp/x"}' });
    requestApproval(turns, { callId: 'c2', name: 'run_command', arguments: '{}' });
    expect(turns[0].parts[0].approval).toBe(true);
    resolveApproval(turns, { callId: 'c2', decision: 'deny' });
    expect(turns[0].parts[0]).toMatchObject({ approval: false, status: 'done', isError: true });
    resolveApproval(turns, { callId: 'c2', decision: 'allow' });
    expect(turns[0].parts[0].decision).toBe('allow');
  });

  it('запрос подтверждения без предшествующего tool_call создаёт блок', () => {
    const turns = [];
    requestApproval(turns, { callId: 'c3', name: 'ssh', arguments: '{}' });
    expect(turns).toHaveLength(1);
    expect(turns[0].parts[0]).toMatchObject({ type: 'tool', callId: 'c3', approval: true });
  });

  it('финал закрывает незавершённые инструменты', () => {
    const turns = [];
    addToolCall(turns, { callId: 'c4', name: 'write_file', arguments: '{}' });
    finalizeTurn(turns, { text: 'Готово' });
    expect(turns[0].parts[0].status).toBe('done');
    expect(turns[0].parts[1].text).toBe('Готово');
  });
});

describe('chatStream — ошибки и история', () => {
  it('ошибка сервера добавляет отдельный ход и убирает пустой живой', () => {
    const turns = [];
    appendDelta(turns, { kind: 'content', text: '' });
    pushError(turns, 'Бэкенд недоступен');
    expect(turns).toHaveLength(1);
    expect(turns[0]).toMatchObject({ role: 'error', text: 'Бэкенд недоступен' });
  });

  it('сообщение пользователя', () => {
    const t = userTurn({ text: 'Привет', images: ['data:image/png;base64,AAA'] });
    expect(t.role).toBe('user');
    expect(t.images).toHaveLength(1);
  });

  it('история: assistant с инструментами и размышлением, tool-сообщения пропускаются', () => {
    const turns = fromBackendMessages([
      { role: 'user', content: 'вопрос', ts: '2026-12-29T10:00:00Z', attachments: ['/uploads/c/1.txt'] },
      {
        role: 'assistant', content: '', ts: '2026-12-29T10:00:01Z', reasoning: 'сначала прочитаю',
        tools: [{ callId: 'k1', name: 'read_file', arguments: '{"path":"x"}', result: 'ok' }],
      },
      { role: 'tool', content: 'ok', ts: '2026-12-29T10:00:01Z', toolCallId: 'k1' },
      { role: 'assistant', content: 'ответ', ts: '2026-12-29T10:00:02Z' },
    ]);
    expect(turns).toHaveLength(3);
    expect(turns[0]).toMatchObject({ role: 'user', text: 'вопрос' });
    expect(turns[0].images).toEqual(['/uploads/c/1.txt']);
    expect(turns[1].parts.map((p) => p.type)).toEqual(['reasoning', 'tool']);
    expect(turns[1].parts[1]).toMatchObject({ callId: 'k1', result: 'ok', status: 'done' });
    expect(turns[2].parts).toEqual([{ type: 'content', text: 'ответ' }]);
  });
});
