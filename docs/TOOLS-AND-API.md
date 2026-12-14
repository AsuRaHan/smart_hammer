# TOOLS_AND_API.md — инструменты и HTTP/SSE API

## 1. Архитектура инструментов

### Интерфейс — `ITool` (`src/Tools/ITool.h`, namespace `SHam::Systems`)

Чистый виртуальный интерфейс, 4 обязательных метода:

```cpp
virtual std::string getName() const = 0;              // имя в вызовах модели, напр. "read_file"
virtual std::string getDescription() const = 0;       // «когда и зачем использовать» для модели
virtual nlohmann::json getParameters() const = 0;     // JSON-схема (OpenAI function-tools: {type, properties, required})
virtual std::string execute(const nlohmann::json& args) const = 0; // ядро: JSON → строка
```

### Реестр — `ToolRegistry` (`src/Llm/ToolRegistry.{h,cpp}`, namespace `SHam::Llm`)

- Конструктор принимает `vector<shared_ptr<ITool>> localTools` + `vector<unique_ptr<McpClient>> mcpClients`,
  сразу вызывает `RebuildSpecs()`.
- Хранит `m_localTools`, `m_mcp`, `m_specs` (`vector<ToolSpec>`).
- `BuildSpecs()` → полный список схем для отправки модели.
- `RegisterTool(shared_ptr<ITool>)` — динамическая регистрация доп. тула.
- `SetDefaultEnabled(vector<string>)` — стартовый набор (из конфига `tools.default_enabled`);
  пустой список = «всё включено».
- `ResetToDefault()`, `EnableTools(...)`, `DisableTools(...)`, `IsToolEnabled(name)`,
  `AllToolEntries()`, `Resolve(name)`, `McpServersCount()`, `ServerIds()`.
- Внутренние: `RebuildSpecs()`, `CollectAllSpecs()`, `IsRegisteredTool()`, `ListToolNames()`,
  `FindDescription()`.
- Константа `kNamespaceSep = "__"`.

### Исполнитель — `ToolExecutor` (`src/Llm/ToolExecutor.{h,cpp}`, namespace `SHam::Llm`)

- `static constexpr size_t kMaxToolResultBytes = 20 * 1024;` (20 КБ) — обрезка результата.
- `static constexpr int kMaxRepeats = 300;` — лимит повторов одного вызова за turn.
- Конструктор: `ToolExecutor(ToolRegistry& registry, ToolCallEvent onCall, ToolResultEvent onResult)`.
- `Execute(input, callId, name, arguments, ToolStep& step)` — парсит JSON, пробрасывает события
  `onCall`/`onResult`, резолвит через `registry.Resolve`, вызывает `execute` (локальный) или
  `CallTool` (MCP), ловит исключения, обрезает результат до 20 КБ.
- `IsLooping(name, arguments)` — детект зацикливания по сигнатуре `name|arguments`;
  `ResetTurn()` сбрасывает счётчик.

### Связка

`AgentSystem::Init` собирает `m_localTools`, MCP-клиенты → создаёт движок через
`LlmEngineFactory::Create(config, tools, mcpClients, token)`. Движок (`Llm::LlmEngine`)
вызывает `ToolExecutor` для каждого tool-call и пробрасывает события в `EventBus`.

---

## 2. Встроенные инструменты

Полный список (`getName()` → класс/файл → параметры):

| Имя | Класс/файл | Параметры |
|---|---|---|
| `read_file` | `ReadFileTool` (`ReadFileTool.{h,cpp}`) | `path` (req), `start_line`, `end_line` |
| `edit_file` | `EditFileTool` (`EditFileTool.{h,cpp}`) | `path`, `old_string`, `new_string`, `replace_all` (req: первые 3) |
| `write_file` | `WriteFileTool` (`WriteFileTool.{h,cpp}`) | `path`, `content` (req) |
| `list_dir` | `ListDirTool` (`ListDirTool.{h,cpp}`) | `path` (req) |
| `delete_file` | `DeleteFileTool` (`DeleteFileTool.{h,cpp}`) | `path`, `type` ∈ {file, dir, any} (req) |
| `run_command` | `RunCommandTool` (`RunCommandTool.{h,cpp}`) | `command` (req), `timeout_sec`, `cwd` |
| `search_text` | `GrepTool` (`GrepTool.{h,cpp}`) | `pattern` (req), `path`, `file_glob`, `regex`, `case_sensitive`, `max_matches` |
| `file_glob_search` | `FileGlobSearchTool` (`FileGlobSearchTool.{h,cpp}`) | `pattern` (req) |
| `web_search` | `WebSearchTool` (`WebSearchTool.{h,cpp}`) | `query` (req) |
| `browse_web` | `BrowseWebTool` (`BrowseWebTool.{h,cpp}`) | `url` (req) |
| `github` | `GitHubTool` (`GitHubTool.{h,cpp}`) | `action` ∈ {repo_info, list_dir, read_file, search_repos}, `owner`, `repo`, `path`, `ref`, `query`, `sort` (req: action) |
| `ssh` | `SshTool` (`SshTool.{h,cpp}`) | `server`, `command` (req), `sudo` |
| `wait_tool` | `WaitTool` (`WaitTool.{h,cpp}`) | `seconds` (req) |
| `get_time` | `GetTimeTool` (`GetTimeTool.{h,cpp}`) | — |
| `working_directory` | `WorkingDirectoryTool` (`WorkingDirectoryTool.{h,cpp}`) | `path` (req) |
| `rag_search` | `RagTool` (`RagTool.{h,cpp}`) | `query` (req) — только если `RagSystem` |
| `memory` | `MemoryTool` (`MemoryTool.{h,cpp}`, const `kToolName`) | `action` ∈ {remember, recall, forget} — только если `MemorySystem` |
| `delegate_task` | `DelegateTaskTool` (`DelegateTaskTool.{h,cpp}`) | `task` (req), `context`, `max_steps` (1..250, def 150) |

**Реально зарегистрировано в `AgentSystem::Init`:** ReadFile, EditFile, ListDir, WriteFile,
DeleteFile, RunCommand, GitHub, Grep, FileGlobSearch, WebSearch, BrowseWeb, Ssh, DelegateTask.
RAG/Memory — условно (если система зарегистрирована). `GetTime`, `WorkingDirectory` —
закомментированы/неактивны.

### Примеры параметров

- **`read_file`** — читает текстовый файл; `path` обязателен, `start_line`/`end_line`
  ограничивают окно (по умолчанию 200 строк, максимум 2000).
- **`edit_file`** — точечная правка; `old_string` обязателен и уникален,
  `replace_all` заменяет все вхождения.
- **`write_file`** — перезаписывает файл; `content` обязателен.
- **`list_dir`** — список содержимого директории; `path` обязателен.
- **`delete_file`** — удаление; `type` ∈ {file, dir, any} (папку удаляет рекурсивно).
- **`run_command`** — запуск shell-команды; `timeout_sec` клампится `1..600`,
  жёсткий лимит вывода 32 КБ. `cwd` защищён от выхода за пределы корня.
- **`search_text`** — поиск текста/regex по файлам; `pattern` обязателен.
- **`file_glob_search`** — поиск файлов по glob-паттерну.
- **`web_search`** — поиск в интернете (Serper.dev).
- **`browse_web`** — загрузка веб-страницы по URL.
- **`github`** — read-only доступ к GitHub REST API (repo_info, list_dir, read_file,
  search_repos).
- **`ssh`** — SSH-сессии к удалённым серверам (кэш сессий, handshake + auth по паролю/ключу,
  регистрация через секцию `ssh` в config.json).
- **`wait_tool`** — ожидание `seconds` (задержка/синхронизация).
- **`get_time`** — текущее время.
- **`working_directory`** — переключение рабочей директории агента.
- **`rag_search`** — семантический поиск по файлам проекта (только если RAG активен).
- **`memory`** — доступ к долгосрочной памяти (remember/recall/forget; только если MemorySystem).
- **`delegate_task`** — делегирует изолированную подзадачу субагенту с чистым контекстом.

---

## 3. Механизмы безопасности путей

Единый паттерн в файловых инструментах (`ReadFileTool`, `EditFileTool`, `WriteFileTool`,
`ListDirTool`, `DeleteFileTool`, `GrepTool`, `RunCommandTool`):

```cpp
const std::filesystem::path root = std::filesystem::current_path();
const std::filesystem::path abs  = (root / path).lexically_normal();
const std::filesystem::path rel  = abs.lexically_relative(root);
if (!rel.empty() && *rel.begin() == "..")
    return "Error: path escapes the project root: '...'";
```

- `ReadFileTool.cpp:108-113`, `EditFileTool.cpp:148-153`, `WriteFileTool.cpp`,
  `ListDirTool.cpp:62-72`, `DeleteFileTool.cpp:48-54`,
  `GrepTool.cpp:206-211` (там `subPath`),
  `RunCommandTool.cpp:631-643` (для `cwd`, ошибка `"cwd escapes the project root"`).
- Дополнительно `RunCommandTool`: `timeout_sec` клампится `std::clamp(..., 1, 600)`,
  жёсткий лимит вывода `kMaxOutputBytes = 32 * 1024` (32 КБ) с пометкой truncation.
- `ReadFileTool`/`EditFileTool`/`GrepTool`/`RunCommandTool` санят UTF-8 (`SanitizeUtf8`)
  перед выводом.
- `ReadFileTool` дополнительно ограничивает окно строк (`kDefaultWindow=200`,
  `kMaxWindow=2000`) и байты (`kMaxBytes=16*1024`).

---

## 4. Управление инструментами извне

### Через конфиг

- `tools.default_enabled` — стартовый включённый набор.
- `tools.disabled` — забаненные инструменты.

### Через API

- `POST /api/tools/enable` — `{tools:[...]}` → включить.
- `POST /api/tools/disable` — `{tools:[...]}` → выключить.
- `GET /api/tools` — список: `{name, description, enabled, kind}`.
- WebSocket-кадр `tools` — `{action?}`.

### Логика в `ToolRegistry`

- `m_filterEnabled` (режим «только включённые»), `m_defaultEnabled`, `m_enabledTools`.
- `IsToolEnabled` — если фильтр выключен → true для всех; иначе только для
  зарегистрированных.

### `manage_tools` не может выключить себя

- В `DisableTools` есть `if (name == "manage_tools") continue;` (`ToolRegistry.cpp:170-171`).
- `IsToolEnabled` всегда возвращает true для `manage_tools` (строка 96).
- В `RebuildSpecs` для `manage_tools` в режиме «только включённые» дописывается хинт со
  списком спящих тулов.
- Примечание: отдельного класса `ManageTools` в коде нет — это логика внутри `ToolRegistry`
  (упоминается в docs как `manage_tools`).

---

## 5. MCP-инструменты и `DelegateTaskTool`

### MCP (в `AgentSystem.cpp:146-210`)

- Включается `mcp.enabled` в конфиге; подключение серверов (строки-URL или
  `{url, id}`).
- ID авто-генерируется из URL (`GenerateServerId`).
- Имена тулов префиксируются: `"<serverId>__<toolName>"` (`kNamespaceSep = "__"`).
- `CollectAllSpecs`/`AllToolEntries`/`Resolve`/`IsRegisteredTool`/`ListToolNames` —
  везде префиксуют/депрефиксят.
- `Resolve` разбирает имя по `__`: локальный → имя как есть; MCP → `serverId` + `toolName`.

### `DelegateTaskTool` (`src/Tools/DelegateTaskTool.{h,cpp}`)

- Делегирует изолированную подзадачу субагенту с чистым контекстом.
- Создаёт изолированный `EngineConfig` субагента: `maxToolIterations = max_steps`,
  `temperature = min(temp, 0.35)`, `vision = false`, свой systemPrompt.
- **Фильтрует самого себя:** `if (t->getName() != getName())` — `delegate_task` не
  передаётся субагенту (защита от рекурсии, `DelegateTaskTool.cpp:102-106`).
- Пробрасывает tool-call/result события в EventBus с пометкой `subagent:<name>`,
  но без ChatDelta-стрима.
- Субагент получает доступ ко всем остальным инструментам проекта
  (read_file, edit_file, write_file, search_text, file_glob_search, run_command,
  memory и др.).

---

## 6. HTTP/SSE REST API

`HttpServer` (`src/Systems/HttpServer.{h,cpp}`) — статический веб-сервер (cpp-httplib)
+ REST API. Служит корнем `/` (статика из `web/`), монтирует `/uploads` →
`data/<chats>/uploads`, обслуживает API.

Настройка: `http.enabled` (default true), `http.host` (`0.0.0.0`), `http.port` (8080),
`http.root` (`web`). Конфиг захватывается один раз (`m_cfg = &ctx.config`).

### Сводная таблица

| Метод | Путь | Назначение | Запрос | Ответ |
|---|---|---|---|---|
| GET | `/api/health` | health-check | — | `{status:"ok"}` |
| GET | `/api/working-directory` | текущий CWD агента | — | `{ok, cwd}` |
| POST | `/api/working-directory` | смена CWD | `{path}` | `{ok, cwd}` / 400 `{ok:false}` / 500 `{no_working_dir}` |
| GET | `/api/config` | весь конфиг как JSON | — | raw config |
| POST | `/api/config` | частичное обновление | `{ключи...}` | `{ok:true}` / 400 `{unknown_key_X}` / 500 |
| GET | `/api/config/reset` | сброс в дефолты | — | `{ok, success}` |
| GET | `/api/config/export` | скачать config.json | — | raw JSON + `Content-Disposition: attachment` |
| POST | `/api/config/import` | импорт конфига | JSON-объект | `{ok, success}` |
| POST | `/api/tools/enable` | включить тулы | `{tools:[...]}` | `{ok, payload:{success, action, tools}}` |
| POST | `/api/tools/disable` | выключить тулы | `{tools:[...]}` | `{ok, payload:{...}}` |
| GET | `/api/tools` | список тулов | — | `{ok, payload:{tools:[{name,description,enabled,kind}]}}` |
| GET | `/api/chats` | список чатов | — | `{chats:[{id,title,updated_at,message_count}]}` |
| POST | `/api/chats` | создать чат | `{title?}` | 201 `{id, title}` |
| GET | `/api/chats/:id` | чат целиком | — | `{id,title,created_at,updated_at,messages[]}` |
| GET | `/api/chats/:id/messages` | порция сообщений (cursor) | `?before=&limit=` | `{id,title,created_at,updated_at,total,limit,loaded,has_more,before,messages[]}` |
| DELETE | `/api/chats/:id` | удалить чат | — | 200 `{ok}` / 404 |

### WebSocket — стриминг ответа

`WebSocketServer` (`src/Systems/WebSocketServer.{h,cpp}`) —
`ws://<host>:<ws.port>/ws` (default port 8081, path `/ws`, конфиг `ws.enabled`,
`ws.host`, `ws.port`, `ws.path`).

`AgentSystem` эммитит в EventBus: `ChatDelta` (каждый тик), `ChatResponse` (финал хода),
`ChatToolCall`, `ChatToolResult`, `ChatUsage`, `ChatListChanged`. `WebSocketServer`
подписан на них и конвертирует в JSON-кадры, которые `Enqueue`-тся в очередь клиента.
Для каждой сессии (`clientId = "c"+N`) запущен sender-поток; очередь имеет soft-cap
`kMaxOutgoing=1000` (защита от утечки памяти на длинном reasoning-стриме).

**Формат кадров (все — `{type, payload}`):**

| type | payload | Назначение |
|---|---|---|
| `assistant_delta` | `{chatId, text, kind:"content"\|"reasoning"}` | живой тик ответа |
| `assistant` | `{chatId, text, reasoning}` | финальный ответ |
| `assistant` (ошибка) | `{chatId, message}` | при ошибке хода |
| `tool_call` | `{chatId, callId, name, arguments}` | модель решила вызвать тул |
| `tool_result` | `{chatId, callId, name, result, isError}` | результат тула |
| `usage` | `{chatId, n_ctx, used, pct, ok}` | использование контекста |
| `chat_list` | `{chats:[...]}` | список чатов |
| `chat_history` | `{messages:[...]}` | история чата |
| `tools_list` | `{tools:[...]}` | список тулов |
| `status` | `{state:"ready", clientId}` | статус сессии |
| `pong` | `{}` | ответ на пинг |

**Протокол клиента (входящие кадры):**

| type | payload | Назначение |
|---|---|---|
| `chat` | `{chatId, text, images[]}` | новый ход |
| `stop` | `{chatId}` | остановить ход |
| `chat_load` | `{chatId}` | загрузить историю |
| `tools` | `{action?}` | управлять тулами |
| `ping` | — | keepalive |

Дополнительно: `SendChatList` при подключении; `SendChatHistory` по `chat_load`;
reconnect с экспоненциальной задержкой на клиенте.

### Статика и mounting

- `/` — корень статической директории `web/` (HTML, CSS, favicon, JS).
- `/uploads` — монтирование `data/<chats>/uploads` (вложения чатов: data-URL → rel-path
  `<chatId>/<uuid>.txt`).
- Глобальный error-handler: 404 для `/api/*` → JSON `{error, path}`.

---

## 7. Взаимодействие с другими модулями

- **`Llm::ToolRegistry` / `Llm::ToolExecutor`** — ядро управления и выполнения.
- **События** (`src/Events/ChatEvents.h`, namespace `SHam::Events`):
  - `ChatToolCall` — `{clientId, chatId, callId, name, arguments}` (модель решила вызвать тул).
  - `ChatToolResult` — `{clientId, chatId, callId, name, result}`.
  - `ChatDelta`, `ChatResponse`, `ChatUsage`, `ChatListChanged`, `ChatStop`.
- `ToolExecutor` пробрасывает `ChatToolCall`/`ChatToolResult` в хендлеры, подписанные
  `AgentSystem` → `EventBus` → UI (WebSocket-кадры `tool_call`/`tool_result`).
- `DelegateTaskTool` использует `Llm::LlmEngineFactory::Create` и `Core::EventBus`.
- `McpClient` (`src/Systems/McpClient.h`) — клиент SSE-серверов MCP.
