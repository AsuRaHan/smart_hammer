/**
 * Свертка событий WebSocket в «ходы» диалога (чистые функции, без Vue).
 *
 * Модель данных повторяет то, что реально шлёт WebSocketServer.cpp:
 *   assistant_delta {chatId, text, kind: 'reasoning'|'content'}  — кусочек текста
 *   tool_call       {chatId, callId, name, arguments}            — модель вызвала инструмент
 *   tool_result     {chatId, callId, name, result}               — результат инструмента
 *   tool_approval_request {chatId, callId, name, arguments}      — нужно решение человека (HITL)
 *   assistant|error {chatId, text, reasoning}                    — финал хода
 *
 * Один «ход» ассистента = один объект Turn с массивом parts, где части идут
 * в порядке появления: размышление → текст → инструмент → текст → …
 * Функции мутируют переданный массив (в магазине это реактивный массив Pinia),
 * поэтому их удобно тестировать на обычных массивах.
 */
import { uid } from './format.js';

/** Сообщение пользователя (локально, до ответа сервера). */
export function userTurn({ text = '', images = [] } = {}) {
  return { id: uid('u'), role: 'user', ts: new Date().toISOString(), text, images: [...images] };
}

/** Служебная строка (например, «история загружена не полностью»). */
export function systemTurn(text) {
  return { id: uid('s'), role: 'system', ts: new Date().toISOString(), text };
}

function toolPart({ callId, name, arguments: args, result = '', isError = false, status = 'done' }) {
  return {
    type: 'tool',
    callId: callId || uid('call'),
    name: name || '',
    arguments: typeof args === 'string' ? args : JSON.stringify(args ?? {}),
    result: typeof result === 'string' ? result : JSON.stringify(result ?? ''),
    isError: Boolean(isError),
    status,
    approval: false,
  };
}

/**
 * Сообщение из истории (MessageToJson в ChatJson.cpp) → Turn.
 * role="tool" пропускаем: результаты уже лежат в assistant.tools.
 * @returns {object|null}
 */
export function fromBackendMessage(m) {
  if (!m || typeof m !== 'object') return null;
  const ts = m.ts || '';
  if (m.role === 'user') {
    return {
      id: uid('m'), role: 'user', ts,
      text: m.content || '',
      images: Array.isArray(m.attachments) ? m.attachments : [],
    };
  }
  if (m.role === 'system') {
    return { id: uid('m'), role: 'system', ts, text: m.content || '' };
  }
  if (m.role === 'assistant') {
    const parts = [];
    if (m.reasoning) parts.push({ type: 'reasoning', text: m.reasoning });
    for (const t of m.tools || []) parts.push(toolPart(t));
    if (m.content) parts.push({ type: 'content', text: m.content });
    if (!parts.length) return null;
    return { id: uid('m'), role: 'assistant', ts, parts, streaming: false };
  }
  return null;
}

/** @param {object[]} list @returns {object[]} */
export function fromBackendMessages(list) {
  return (Array.isArray(list) ? list : []).map(fromBackendMessage).filter(Boolean);
}

/** true, если в ходе есть хоть что-то видимое: текст или блок инструмента. */
export function hasVisibleParts(turn) {
  return (turn.parts || []).some((p) => p.type === 'tool' || (p.text || '').trim().length > 0);
}

/** Последний незавершённый ход ассистента или null. */
export function findStreamingTurn(turns) {
  for (let i = turns.length - 1; i >= 0; i--) {
    const t = turns[i];
    if (t.role === 'assistant' && t.streaming) return t;
  }
  return null;
}

/** Начинает «живой» ход (пустой пузырь с индикатором), если его ещё нет. */
export function beginAssistantTurn(turns) {
  const existing = findStreamingTurn(turns);
  if (existing) return existing;
  const turn = { id: uid('a'), role: 'assistant', ts: new Date().toISOString(), parts: [], streaming: true };
  turns.push(turn);
  return turn;
}

/** Кусочек текста: накапливается в последней части того же типа. */
export function appendDelta(turns, { kind, text } = {}) {
  const turn = beginAssistantTurn(turns);
  const type = kind === 'reasoning' ? 'reasoning' : 'content';
  const last = turn.parts[turn.parts.length - 1];
  if (last && last.type === type) last.text = (last.text || '') + (text || '');
  else turn.parts.push({ type, text: text || '' });
  return turn;
}

/** Модель вызвала инструмент — добавляем блок инструмента и закрываем текущую текстовую часть. */
export function addToolCall(turns, { callId, name, arguments: args } = {}) {
  const turn = beginAssistantTurn(turns);
  const part = toolPart({ callId, name, arguments: args, status: 'running' });
  turn.parts.push(part);
  return part;
}

function findToolPart(turns, callId) {
  if (!callId) return null;
  for (let i = turns.length - 1; i >= 0; i--) {
    const t = turns[i];
    if (t.role !== 'assistant' || !Array.isArray(t.parts)) continue;
    for (let j = t.parts.length - 1; j >= 0; j--) {
      const p = t.parts[j];
      if (p.type === 'tool' && p.callId === callId) return p;
    }
  }
  return null;
}

/** Результат инструмента пришёл — заполняем блок. */
export function completeToolCall(turns, { callId, result, isError } = {}) {
  const part = findToolPart(turns, callId);
  if (!part) return null;
  part.result = typeof result === 'string' ? result : JSON.stringify(result ?? '');
  part.isError = Boolean(isError);
  part.status = 'done';
  part.approval = false;
  return part;
}

/** Запрос на подтверждение опасного действия (HITL). */
export function requestApproval(turns, { callId, name, arguments: args } = {}) {
  let part = findToolPart(turns, callId);
  if (!part) {
    const turn = beginAssistantTurn(turns);
    part = toolPart({ callId, name, arguments: args, status: 'running' });
    turn.parts.push(part);
  }
  part.approval = true;
  part.status = 'running';
  if (!part.name && name) part.name = name;
  return part;
}

/** Пользователь ответил на запрос подтверждения. */
export function resolveApproval(turns, { callId, decision } = {}) {
  const part = findToolPart(turns, callId);
  if (!part) return null;
  part.approval = false;
  part.decision = decision;
  if (decision === 'deny') {
    part.status = 'done';
    part.isError = true;
    if (!part.result) part.result = 'Отклонено пользователем';
  }
  return part;
}

/**
 * Финальное сообщение хода (type="assistant" или "error").
 * Если стрим был — завершаем живой ход и подменяем текст последней content-части
 * финальным (он же приходит целиком). Если стрима не было (например, переподключение)
 * — добавляем готовый ход.
 */
export function finalizeTurn(turns, { text = '', reasoning = '', error = false } = {}) {
  const turn = findStreamingTurn(turns);

  if (!turn) {
    const parts = [];
    if (reasoning) parts.push({ type: 'reasoning', text: reasoning });
    if (text) parts.push({ type: 'content', text });
    if (!parts.length) return null;
    const created = { id: uid('a'), role: error ? 'error' : 'assistant', ts: new Date().toISOString(), parts, streaming: false };
    turns.push(created);
    return created;
  }

  turn.streaming = false;
  // Незавершённые блоки инструментов закрываем, чтобы не осталось «вечного» спиннера.
  for (const p of turn.parts) {
    if (p.type === 'tool' && p.status === 'running') {
      p.status = 'done';
      p.approval = false;
    }
  }

  if (error) {
    turn.role = 'error';
    if (text) turn.parts.push({ type: 'content', text });
    return turn;
  }

  if (reasoning && !turn.parts.some((p) => p.type === 'reasoning')) {
    turn.parts.unshift({ type: 'reasoning', text: reasoning });
  }
  if (text) {
    let lastContent = null;
    for (let i = turn.parts.length - 1; i >= 0; i--) {
      if (turn.parts[i].type === 'content') { lastContent = turn.parts[i]; break; }
    }
    if (lastContent) lastContent.text = text;
    else turn.parts.push({ type: 'content', text });
  }
  // Пустые текстовые части (например, одни только пробелы) убираем.
  turn.parts = turn.parts.filter((p) => p.type === 'tool' || (p.text || '').trim().length > 0);
  return turn;
}

/**
 * Ошибка сервера: завершаем живой ход (если был) и добавляем отдельный ход с ошибкой.
 * @returns {object} ход с ошибкой
 */
export function pushError(turns, text) {
  const turn = findStreamingTurn(turns);
  if (turn) {
    finalizeTurn(turns, {});
    if (!hasVisibleParts(turn)) turns.splice(turns.indexOf(turn), 1);
  }
  const err = { id: uid('e'), role: 'error', ts: new Date().toISOString(), text: text || 'Ошибка сервера' };
  turns.push(err);
  return err;
}

/** Соединение оборвалось посреди хода: снимаем признак стрима, помечаем ход. */
export function abortStreaming(turns) {
  const turn = findStreamingTurn(turns);
  if (!turn) return null;
  turn.streaming = false;
  turn.aborted = true;
  for (const p of turn.parts) {
    if (p.type === 'tool' && p.status === 'running') {
      p.status = 'done';
      p.approval = false;
    }
  }
  if (!hasVisibleParts(turn)) turns.splice(turns.indexOf(turn), 1);
  return turn;
}

/** true, если в чате идёт генерация. */
export function isStreaming(turns) {
  return Boolean(findStreamingTurn(turns));
}
