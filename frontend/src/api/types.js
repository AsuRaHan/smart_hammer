/**
 * Типы SHam API (JSDoc-аннотации).
 *
 * Ориентир — бэкенд: src/Systems/HttpServer.cpp (HTTP), WebSocketServer.cpp (WS),
 * ChatJson.cpp (сериализация сообщений). Проект на чистом JS, поэтому это не
 * TypeScript-интерфейсы, а документация и подсказки для редактора.
 */

/**
 * @typedef {'user'|'assistant'|'system'|'tool'} BackendRole
 */

/**
 * Сообщение в истории чата (MessageToJson в ChatJson.cpp).
 * @typedef {Object} BackendMessage
 * @property {BackendRole} role
 * @property {string} content
 * @property {string} ts              ISO-8601 UTC
 * @property {string[]} [attachments] URL вида /uploads/<chatId>/<id>.txt (data-URL внутри)
 * @property {string} [reasoning]
 * @property {{callId:string, name:string, arguments:string, result:string}[]} [tools]
 * @property {string} [toolCallId]
 */

/**
 * @typedef {Object} ChatSummary
 * @property {string} id
 * @property {string} title
 * @property {string} updated_at
 * @property {string} folderId     только в HTTP /api/chats (в WS chat_list отсутствует)
 * @property {number} message_count
 */

/**
 * @typedef {Object} Folder
 * @property {string} id            "root" для корня
 * @property {string} name
 * @property {string} parentId      "" для корня
 * @property {string} created_at
 * @property {string} updated_at
 */

/**
 * @typedef {Object} Tool
 * @property {string} name
 * @property {string} description
 * @property {boolean} enabled
 * @property {'local'|'mcp'} kind
 */

/**
 * Фрагмент config.json, который использует фронтенд.
 * @typedef {Object} AppConfig
 * @property {{name?: string, version?: string}} [app]
 * @property {{port?: number, host?: string, root?: string}} [http]
 * @property {{port?: number, host?: string, path?: string, enabled?: boolean}} [ws]
 * @property {{n_ctx?: number, model?: string, vision?: boolean, temperature?: number}} [llm]
 */

/**
 * Метрика заполнения окна модели (WS type="usage").
 * @typedef {Object} UsageInfo
 * @property {number} n_ctx
 * @property {number} used
 * @property {number} pct
 * @property {boolean} ok
 */

/**
 * Информация о рабочей директории агента (GET /api/working-directory).
 * @typedef {Object} WorkingDirectory
 * @property {boolean} ok
 * @property {string} cwd
 */

/**
 * Страница истории (GET /api/chats/:id/messages?before=&limit=).
 * @typedef {Object} MessagesPage
 * @property {string} id
 * @property {string} title
 * @property {number} total
 * @property {number} limit
 * @property {number} loaded
 * @property {boolean} has_more
 * @property {string} before
 * @property {BackendMessage[]} messages
 */

/**
 * Часть «хода» ассистента в UI (utils/chatStream.js).
 * @typedef {Object} Part
 * @property {'reasoning'|'content'|'tool'} type
 * @property {string} [text]            для reasoning/content
 * @property {string} [callId]          для tool
 * @property {string} [name]            для tool
 * @property {string} [arguments]       для tool (JSON-строка)
 * @property {string} [result]          для tool
 * @property {boolean} [isError]        для tool
 * @property {'running'|'done'} [status] для tool
 * @property {boolean} [approval]       для tool: ждёт решения пользователя (HITL)
 */

/**
 * Ход диалога в UI: сообщение пользователя или ответ ассистента из частей.
 * @typedef {Object} Turn
 * @property {string} id
 * @property {'user'|'assistant'|'system'|'error'} role
 * @property {string} ts
 * @property {string} [text]
 * @property {string[]} [images]
 * @property {Part[]} [parts]
 * @property {boolean} [streaming]
 * @property {boolean} [aborted]
 */
