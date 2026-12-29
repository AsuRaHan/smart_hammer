# Веб-интерфейс SHam (Vue 3)

Клиент для локального агента Smart Hammer: чат со стримингом ответов, блок
«Размышления», шаги инструментов с подтверждением опасных действий (HITL),
список чатов, рабочая директория агента, метрика заполнения контекста,
тёмная и светлая темы.

Стек: **Vue 3 + Pinia + Vite**, Markdown — `marked` + `DOMPurify` (в бандле,
без CDN). Backend не меняется — используется существующий HTTP/WebSocket API
(`src/Systems/HttpServer.cpp`, `src/Systems/WebSocketServer.cpp`).

## Разработка

```bash
cd frontend
npm install
npm run dev        # http://localhost:5173
```

Vite проксирует `/api` → `http://localhost:8090` и `/ws` → `ws://localhost:8091`
(см. `vite.config.js`), поэтому SHam должен быть запущен.

## Production: отдача через HttpServer

```bash
cd frontend
npm run build      # результат в frontend/dist/
```

В `config.json` укажите папку сборки как корень статики и перезапустите SHam:

```json
"http": { "enabled": true, "host": "0.0.0.0", "port": 8090, "root": "frontend/dist" }
```

Интерфейс откроется на `http://localhost:8090`. Приложение само узнаёт порт и путь
WebSocket из `GET /api/config` (`ws.port`, `ws.path`) и подключится к
`ws://<host>:8091/ws`. Если статику раздаёт обратный прокси, адрес WS можно задать
явно: `window.__SHAM_WS_URL__ = 'wss://example.com/ws'` (например, в `index.html`).

## Тесты

```bash
npm test           # vitest: свёртка событий WS в ходы диалога, Markdown-санитайзер, форматирование
```

## Структура `src/`

| Файл | Назначение |
|---|---|
| `App.vue` | каркас: сайдбар, лента, поле ввода; связывает store с WebSocket |
| `stores/config.js` | `GET /api/config` → адрес WS, `llm.n_ctx`, `llm.vision`; рабочая директория |
| `stores/chats.js` | список чатов, история по чатам, маршрутизация событий WS, отправка/стоп/подтверждение |
| `utils/chatStream.js` | чистые функции: события `assistant_delta` / `tool_call` / `tool_result` / `tool_approval_request` / `assistant` → «ходы» диалога |
| `utils/markdown.js` | Markdown → очищенный HTML |
| `composables/useWebSocket.js` | соединение с reconnect и ping |
| `components/` | `AppSidebar`, `ChatListItem`, `WorkingDirectory`, `MessageList`, `MessageTurn`, `ReasoningBlock`, `ToolBlock`, `ComposerInput`, `UsageMeter`, `ConnectionPill`, `Icon` |

## Отладка

Лог фронтенда выключен по умолчанию. Включить: `window.__SHamDebug = true`,
`localStorage.setItem('sham.debug', '1')` или `?debug=1`.
