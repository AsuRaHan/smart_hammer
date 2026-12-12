# Задача: веб-страница управления доступными инструментами (Tool Manager)

**Статус:** планирование / для реализации через субагентов.
**Локально, не коммитить без команды пользователя.**

---

## Что нужно сделать

Добавить отдельную веб-страницу в `web/`, где пользователь из веб-интерфейса может
**включать и отключать** доступные инструменты агента в реальном времени (toggle-переключатель на каждом туле).

Страница — часть уже существующего веб-интерфейса, не отдельное приложение.

---

## ⚠️ ВАЖНО: факты-карта (проверено против кода 2026-12-15)

Документ и прежние заметки в памяти описывали **спланированную**, но ещё не реализованную
архитектуру. Реальный код отличается. Ребята-исполнители работают по фактам ниже.

### 1. Хранение / где что лежит
- **НЕТ класса `Store`.** Хранилище чатов — `src/Systems/ChatStore.h` (`class ChatStore : public Core::System`).
  В нём **НЕТ** `ToolsState()`, `AddToolState`, `GetToolState`.
- **НЕТ класса `ManageToolsTool`.** Механизм enable/disable реален, но без отдельного тула:
  `LlmEngine::EnableTools()/DisableTools()` → `ToolRegistry::EnableTools()/DisableTools()`
  → `RebuildSpecs()`. **НЕ** пересоздание движка (`RebuildEngine` не существует).
- **НЕТ отдельного `WebSocketController`.** Контроль клиента живёт прямо в
  `WebSocketServer.cpp` (`OnClientMessage`). **НЕТ** `SendToolListResponse`/`SendConfigResponse`.
- **НЕТ метода `RebuildEngine`.** Переключение тулов = rebuild-схем, не rebuild-движка.

### 2. Как сейчас применяется policy инструментов
- `config.json` секция `tools`:
  - `default_enabled` — список имён, включаемых по умолчанию (MCP не в списке → спят).
  - `disabled` — жёсткий бан; такие тулы вообще не регистрируются (в `AgentSystem`, пока
    все локальные тулы добавляются в `m_localTools` независимо, см. факт 4 — это, возможно,
    ещё не доведено, надо проверять).
- **Пока не найдено прямого вызова `SetDefaultEnabled`** из конфига в `AgentSystem`.
  То есть «режим только включённых» может не применяться из конфига — проверить.
  (Метод `SetDefaultEnabled` объявлен в `ToolRegistry.h`, но не вызывается из кода — по крайней
  мере в `AgentSystem.cpp`.)

### 3. Как реально менять включённость (это и есть рычаг)
- `LlmEngine` — public member `AgentSystem::m_llmClient`, тип `std::unique_ptr<SHam::Llm::LlmEngine>`.
  `AgentSystem` — полноценная `Core::System`, значит её можно достать из system-map:
  `m_systems->Get<AgentSystem>()` (или `Get<Systems::AgentSystem>()`).
- Через `LlmEngine`:
  - `ToolSpecs() const` — возвращает **только включённые** тулы (то, что реально в промпте).
  - `Registry()` — доступ к `ToolRegistry`, но `ListToolNames`/`FindDescription`/`CollectAllSpecs`
    у него **приватные**.
  - `IsToolEnabled(name)`, `EnableTools(names)`, `DisableTools(names)`, `ResetToDefault()`.
  - `McpServersCount()`, `ServerIds()`.
- `ITool` (`src/Tools/ITool.h`) — `getName()`, `getDescription()`, `getParameters()`, `execute()`.
  Описания брать через `ITool::getDescription()`.

### 4. ГАП: показать ВСЕ тулы (включая спящих и забаненных) с описаниями
- `ToolSpecs()` даёт только включённых. Для интерфейса «все тулы с toggle» нужно описание
  **всех** тулов + их состояние.
- В `ToolRegistry` есть приватные `ListToolNames()` и `CollectAllSpecs()`, но они не публичные.
  **Нужно добавить** публичный аксессор, например:
  - `std::vector<ToolSpec> AllSpecs() const` (все тулы, вне зависимости от включённости),
  - либо сделать `ListToolNames()`/`FindDescription()` публичными.
- MCP-тулы отображаются с именем `<serverId>__<toolName>`.

### 5. HTTP vs WebSocket
- REST-API (`/api/config`, `/api/chats`, `/api/working-directory`, `/api/health`) живёт в
  `src/Systems/HttpServer.cpp`.
- WebSocket (`/ws`) — `src/Systems/WebSocketServer.cpp`, только сообщения, нет REST.
- Страница должна разговаривать через **WebSocket** (состояние тулов меняется в реальном времени,
  и это event-stream-природа). Фронтенд уже держит `ws.js` — добавляем case'ы.

### 6. Фронтенд
- Vanilla JS, модули (ESM), без jQuery. Стили — `web/css/style.css` (или отдельный файл).
- Стек: `web/js/ws.js` (роутинг сообщений), `web/js/store.js` (state), `web/index.html` (навигация).
- Пример стиля уже есть — `web/js/settings-page.js` (SCHEMA-ориентированный, но для tool-list
  удобнее явный рендер toggle-списка).

---

## Архитектурный вывод (решение)

1. **Рычаг = `LlmEngine.EnableTools/DisableTools`** (rebuild-схем через `ToolRegistry::RebuildSpecs`,
   движок НЕ пересоздаётся — это дешево и потокобезопасно по факту 2/3).
2. **Публичный аксессор в `ToolRegistry`** (или `LlmEngine`): `AllSpecs() const` + `IsToolEnabled`,
   чтобы контроллер мог отдать список «все тулы + состояние + описание» фронтенду.
3. **Контроллер в `WebSocketServer.cpp`**:
   - `type="tools"` (GET) → список `{name, description, enabled, kind}` (kind = local|mcp).
   - `action="enable"` / `action="disable"` с `params.tools = [имена]` → применяет через
     `LlmEngine`, бросает/возвращает ошибки (`unknown_tool`, `tool is banned`, `already_enabled`).
   - Состояние тулов в конфиге (`tools.default_enabled` / `tools.disabled`) — источник правды;
     текущее состояние = пересечение «зарегистрирован + включён» из `LlmEngine`.
4. **Фронтенд**: новая страница + WebSocket-подписка на `tools`, toggle-интерфейс, обновление
   без перезагрузки. Ссылка из `index.html`.
5. **Не мутить `DelegateTaskTool`** — изолирован (свой ToolRegistry).

---

## Дорожная карта (по шагам)

### A. Back-end: публичный аксессор тулов
- В `ToolRegistry` добавить:
  - `std::vector<ToolSpec> AllSpecs() const;` — все тулы (локальные + MCP-с префиксом),
    вне зависимости от включённости.
  - `bool IsToolEnabled(const std::string& name) const;` — уже есть, убедиться, что виден.
  - `struct ToolEntry { ToolSpec spec; bool enabled; }` либо возвращать пары
    `{name, description, enabled, kind}` — решение за субагентом.
- В `LlmEngine` добавить `std::vector<ToolEntry> AllToolEntries() const` (объединяет
  `Registry().AllSpecs()` + `IsToolEnabled`).

### B. Back-end: WebSocket-контроллер
- В `WebSocketServer.cpp`:
  - `OnClientMessage`: `type == "tools"` → `SendToolsList(clientId)`.
  - `action == "enable"` / `"disable"` с `params.tools` → применить через `LlmEngine`,
    сохранить policy в конфиг (`tools.default_enabled` / `tools.disabled`), ответить
    `{success, ...}`.
  - `SendToolsList(clientId)` — строит JSON из `AgentSystem::m_llmClient->AllToolEntries()`.
  - Broadcast `chat_list`-подобным образом при смене состояния тулов (чтобы другие клиенты
    увидели актуальные toggle).

### C. Frontend: страница
- `web/tools.html` (+ навигация из `index.html` рядом с «Настройками»).
- JS: открыть WebSocket, подписаться на `tools`, рендерить список toggle, отправка
  `enable`/`disable`, локальное обновление без перезагрузки. Vanilla, без jQuery.
- Стили.

### D. Тесты
- `tools` GET возвращает все тулы с корректным `enabled`.
- `enable`/`disable` меняет `ToolSpecs()` (и в промпте, и в ответе).
- Забаненный (`tools.disabled`) тул → `tool is banned`.

---

## Файлы, которые нужно тронуть
- `src/Llm/ToolRegistry.{h,cpp}` — публичный `AllSpecs()` (+ entry-тип).
- `src/Llm/LlmEngine.{h,cpp}` — `AllToolEntries()`.
- `src/Systems/WebSocketServer.cpp` — контроллер `tools`.
- `src/Systems/AgentSystem.{h,cpp}` — доступ к `m_llmClient`, сохранение policy.
- `src/Systems/ChatStore.h` — (если понадобится персистентность; скорее всего, нет).
- `web/tools.html`, `web/index.html`, `web/js/ws.js`, `web/js/store.js`, `web/css/*.css`.

## Файлы-справочники (только чтение)
- `src/Llm/ToolRegistry.{h,cpp}`, `src/Llm/LlmEngine.{h,cpp}`, `src/Tools/ITool.h`
- `src/Systems/WebSocketServer.cpp`, `src/Systems/AgentSystem.{h,cpp}`, `src/Systems/HttpServer.cpp`
- `src/Systems/ChatStore.h`
- `docs/impl-dynamic-tools.md`, `config.json`
- `web/index.html`, `web/js/ws.js`, `web/js/settings-page.js`, `web/css/style.css`

## Ограничения / заметки
- Не мутить `DelegateTaskTool` — изолирован (свой ToolRegistry, без родительского).
- Не пересоздавать `LlmEngine` при переключении тулов — достаточно rebuild-схем.
- MCP-тулы по умолчанию спят (`default_enabled` их не содержит) — показывать, но отмечать «спящие».
- Забаненные (`tools.disabled`) — «закрыты», включить нельзя.
- Локально, не коммитить без команды пользователя.
