# CODEMAP — карта кодовой базы Smart Hammer (SHam)

> Статическая карта проекта, построенная через `tree-sitter` и ручной обзор.
> Позволяет 9B-модели понимать структуру кода без чтения всех файлов подряд.
> При существенных изменениях архитектуры обновлять.

---

## 1. Общая картина

**Smart Hammer (SHam)** — платформа для автономных агентов на базе LLM, написанная на **C++20**.
Состоит из:
- **движка обработки запросов** (`Llm`),
- **системы инструментов** (`Tools`) — действий, которые агент может выполнять,
- **долговременной памяти** (`Memory`, `Rag`),
- **ядра приложения** (`Core`),
- **веб-интерфейса** (`web/`).

**Точка входа:** `src/main.cpp` → `Application` (`Core/Application`).

**Сборка:** CMake, цель — `SHam.exe` в корне. Версии: C++20, OpenSSL, HNSW (встроенный),
tree-sitter (C-грамматики для C++/JS/PHP/Markdown).

---

## 2. Внешние зависимости (`external/`)

| Директория | Назначение |
|---|---|
| `json` | nlohmann/json — парсинг/сериализация JSON |
| `spdlog` | логирование |
| `cpp-httplib` | HTTP-сервер (отдача веб-интерфейса) |
| `libssh2` | SSH-клиент (статическая сборка поверх OpenSSL) |
| `hnswlib` | векторный индекс для RAG |
| `tree-sitter` | C-ядро парсинга |
| `tree-sitter-cpp` | грамматика C++ |
| `tree-sitter-javascript` | грамматика JS |
| `tree-sitter-php` | грамматика PHP |
| `tree-sitter-markdown` | грамматика Markdown |

---

## 3. Ядро (`src/Core/`)

Фундамент приложения — конфигурация, события, логика цикла, рабочая директория.

| Файл | Назначение | Ключевое |
|---|---|---|
| `main.cpp` | точка входа | `int main()` |
| `Application.h/.cpp` | главный класс приложения | `Application::Run()`, `Tick(dt)`, `Render()`, `Shutdown()`, `ParseCommandLine()`, `Init()` |
| `Config.h/.cpp` | конфигурация (JSON) | `Config::Load()`, `Save()`, `Get<T>()`, `Set()`, `Resolve()`, `Find()` |
| `EventBus.h` | шина событий (слабая связанность) | `EventBus::Subscribe<T>()`, `Emit()`, `Dispatch()` |
| `SystemManager.h/.cpp` | регистрация и управление системами | `SystemManager::Register()`, `Systems()` |
| `System.h` | базовый класс системы | `virtual ~System()` |
| `AgentSystem.h/.cpp` | многоагентность | управление под-агентами с отдельными контекстами |
| `ChatJson.h/.cpp` | структура JSON-чата |
| `ChatStore.h/.cpp` | хранилище чатов |
| `ChatUtils.h/.cpp` | утилиты по чатам |
| `Log.h/.cpp` + `Logger.h/.cpp` | логирование (spdlog) |
| `Platform.h/.cpp` | платформенные абстракции |
| `WorkingDirectory.h/.cpp` | рабочая директория агента |

---

## 4. Движок LLM (`src/Llm/`)

Ядро обработки запросов: стриминг, цепочки инструментов, контекст, защита от петель.

| Файл | Назначение | Ключевое |
|---|---|---|
| `LlmEngine.h/.cpp` | ядро обработки запросов | `LlmEngine` — стрим, вызовы, контекст |
| `LlmEngineFactory.h/.cpp` | создание движков | `LlmEngineFactory::Create()` |
| `LlmBackend.h` | интерфейс бэкенда модели |
| `LlmTypes.h` | типы сообщений/запросов |
| `HttpTransport.h/.cpp` | HTTP-транспорт к бэкенду |
| `SseParser.h/.cpp` | парсер SSE-стрима |
| `ContextBudget.h/.cpp` | бюджет контекста (лимиты) |
| `ToolExecutor.h/.cpp` | исполнение инструментов | `ToolExecutor` |
| `ToolRegistry.h/.cpp` | реестр инструментов | `ToolRegistry::AllToolEntries()` |
| `MessageAssembler.h/.cpp` | сборка сообщений в промпт |
| `LoopDetector.h/.cpp` | защита от петель в диалоге |

**`src/Llm/Backends/`** — конкретные бэкенды моделей (локальные/сетевые).

---

## 5. Инструменты (`src/Tools/`)

Агент действует через инструменты. Все производные от `ITool`
(`ITool::getName()`, `getDescription()`, `getParameters()`, `execute(args)`).
`getParameters()` отдаёт JSON-схему в формате OpenAI function-tools.

### Реестр инструментов (всего 26)

| Инструмент | Назначение |
|---|---|
| `read_file` | чтение текстового файла |
| `edit_file` | точечная правка файла |
| `write_file` | запись/создание файла |
| `delete_file` | удаление файла/папки |
| `list_dir` | просмотр содержимого директории |
| `file_glob_search` | поиск файлов по glob-паттерну |
| `search_text` (grep) | поиск текста в файлах |
| `run_command` | выполнение shell-команды |
| `ssh` | команда по SSH на удалённом сервере |
| `wait` | ожидание |
| `browse_web` | загрузка веб-страницы |
| `web_search` | поиск в интернете |
| `github` | чтение GitHub-репозиториев |
| `memory` | долговременная память агента |
| `rag_search` | семантический поиск по коду |
| `repo_map` | карта кодовой базы |
| `delegate_task` | делегирование подзадачи субагенту |
| `working_directory` | смена рабочей директории |
| `get_time` | текущее время |
| `mcp_client` (SshSession/McpClient) | клиент MCP |

**`ApprovalManager.h/.cpp`** — управление одобрением опасных действий
(`IsApprovedForTool()`, `Decide()`, `RequestStop()`, `DefaultRequireApproval()`).

---

## 6. Память (`src/Memory/`, `src/Rag/`, `src/Systems/MemorySystem`)

- **`src/Memory/`** — система долговременной памяти (LTM).
- **`src/Rag/`** — фоновый семантический поиск: `RagSystem.h/.cpp`,
  обёртка `tree_sitter_markdown_wrapper.h`. Векторный индекс — HNSW.
- **`src/Systems/MemorySystem.h/.cpp`** — интеграция памяти в систему.

---

## 7. Системы (`src/Systems/`)

| Файл | Назначение |
|---|---|
| `HttpServer.h/.cpp` | HTTP-сервер (порт ~8090, отдача веб-интерфейса) |
| `WebSocketServer.h/.cpp` | WebSocket (~8091, `/ws`) — связь с UI в реальном времени |
| `McpClient.h/.cpp` | клиент MCP |
| `MemorySystem.h/.cpp` | интеграция LTM |
| `ChatJson.h/.cpp`, `ChatStore.h/.cpp`, `ChatUtils.h/.cpp` | работа с чатами |
| `AgentSystem.h/.cpp` | многоагентность |

---

## 8. Веб-интерфейс (`web/`, `frontend/`)

- `web/` — интерфейс на чистом HTML/JS/CSS (отдаётся по умолчанию).
  `tools.html`, `tools-page.js`, `ws.js`, `store.js`, `style.css` — **Tool Manager**:
  веб-страница для просмотра инструментов и переключения тумблеров.
  Использует `GET /api/tools` и `POST /enable`, `/disable`.
- `frontend/` — интерфейс на Vue 3 + Vite (Pinia, `marked` + `DOMPurify`).
  `stores/chats.js` держит историю по чатам и маршрутизирует события WS,
  `utils/chatStream.js` сворачивает `assistant_delta` / `tool_call` / `tool_result` /
  `tool_approval_request` / `assistant` в ходы диалога; `stores/folders.js` — дерево папок
  (`/api/folders`), `stores/tools.js` — переключатели инструментов, `stores/settings.js` +
  `utils/settingsSchema.js` — редактор `config.json` (merge-patch). Сборка — `npm run build`
  в `frontend/dist`, отдача через `http.root`.

---

## 9. Полезные константы и хелперы

- **`IsValidUtf8(str, &badIndex)`** (`src/Tools/ITool.h`) — валидация UTF-8,
  ловит обрыв до попадания в nlohmann/json (избежание `type_error.316`).
- `Preview/SanitizeUtf8` — определены локально в `.cpp` (в анонимных namespace'ах),
  чтобы не вызывать неоднозначность C2668.

---

## 10. namespace'ы

- `SHam::Systems` — инструменты, системы, движок.
- `SHam::Core` — ядро (Config, Application, EventBus и т.д.).
- `SHam::Llm` — движок обработки запросов.
