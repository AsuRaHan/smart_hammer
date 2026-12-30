# Веб-интерфейс SHam (Vue 3)

Клиент для локального агента Smart Hammer:

- чат со стримингом ответов, блок «Размышления», шаги инструментов с подтверждением опасных действий (HITL);
- список чатов с поиском, деревом папок (создание, переименование, удаление, перенос чата) и подгрузкой истории;
- рабочая директория агента, метрика заполнения контекста, вложения-картинки;
- **Инструменты** — переключатели включения (`/api/tools`), поиск, массовые действия;
- **Настройки** — редактор `config.json` по разделам с отправкой только изменённых полей (merge-patch), экспорт, импорт, сброс к заводским;
- тёмная тема «графит + янтарь» по умолчанию, светлая по кнопке; адаптивность до мобильного.

Стек: **Vue 3 + Pinia + Vite**, Markdown — `marked` + `DOMPurify` (в бандле, без CDN). Backend не меняется — используется существующий HTTP/WebSocket API (`src/Systems/HttpServer.cpp`, `src/Systems/WebSocketServer.cpp`).

## Разработка

```bash
cd frontend
npm install
npm run dev        # http://localhost:5173
```

Vite проксирует `/api` → `http://localhost:8090` и `/ws` → `ws://localhost:8091` (см. `vite.config.js`), поэтому SHam должен быть запущен.

## Production: отдача через HttpServer

```bash
cd frontend
npm run build      # результат в frontend/dist/
```

В `config.json` укажите папку сборки как корень статики и перезапустите SHam:

```json
"http": { "enabled": true, "host": "0.0.0.0", "port": 8090, "root": "frontend/dist" }
```

Интерфейс откроется на `http://localhost:8090`. Приложение само узнаёт порт и путь WebSocket из `GET /api/config` (`ws.port`, `ws.path`) и подключится к `ws://<host>:8091/ws`. Если статику раздаёт обратный прокси, адрес WS можно задать явно: `window.__SHAM_WS_URL__ = 'wss://example.com/ws'` (например, в `index.html`).

## Тесты

```bash
npm test           # vitest: свёртка событий WS в ходы диалога, Markdown-санитайзер, diff конфига, дерево папок
```

## Структура `src/`

| Файл | Назначение |
|---|---|
| `App.vue` | каркас: сайдбар, экраны «Чат / Инструменты / Настройки»; связывает store с WebSocket |
| `stores/config.js` | `GET /api/config` → адрес WS, `llm.n_ctx`, `llm.vision`; рабочая директория |
| `stores/chats.js` | список чатов, история по чатам, маршрутизация событий WS, отправка/стоп/подтверждение |
| `stores/folders.js` | дерево папок (`/api/folders`): ленивая подгрузка детей, CRUD, перенос чата |
| `stores/tools.js` | список инструментов и переключатели (`/api/tools/enable|disable`) |
| `stores/settings.js` | оригинал/черновик `config.json`, diff, сохранение, экспорт/импорт/сброс |
| `utils/chatStream.js` | чистые функции: события `assistant_delta` / `tool_call` / `tool_result` / `tool_approval_request` / `assistant` → «ходы» диалога |
| `utils/configForm.js` | dot-пути, глубокая копия, merge-patch (RFC 7386) |
| `utils/settingsSchema.js` | схема настроек: вкладки → группы → поля |
| `utils/folderTree.js` | помощники дерева папок (счётчики, развёртка) |
| `utils/markdown.js` | Markdown → очищенный HTML |
| `composables/useWebSocket.js` | соединение с reconnect и ping |
| `components/` | `AppSidebar`, `FolderTree`/`FolderNode`, `MoveChatMenu`, `ChatListItem`, `WorkingDirectory`, `MessageList`, `MessageTurn`, `ReasoningBlock`, `ToolBlock`, `ComposerInput`, `UsageMeter`, `ConnectionPill`, `ToolsView`, `SettingsView` (+ `ConfigField`, `StringListEditor`, `SshServersEditor`, `McpServersEditor`), `Icon` |

## Замечания по настройкам

- `POST /api/config` применяет merge-patch и проверяет только верхнеуровневые ключи; на сервер уходят изменившиеся поля, массивы заменяются целиком.
- Параметры LLM, портов и логирования читаются при старте — для их применения нужен перезапуск SHam (это указано в сообщении после сохранения).
- Переключатели на экране «Инструменты» бэкенд сам синхронизирует с `tools.default_enabled`; вручную этот список править обычно не нужно.

## Отладка

Лог фронтенда выключен по умолчанию. Включить: `window.__SHamDebug = true`, `localStorage.setItem('sham.debug', '1')` или `?debug=1`.
