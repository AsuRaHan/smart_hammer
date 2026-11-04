# Класс `SHam::Systems::AgentSystem`

**Координатор чата** — связующее звено между веб-интерфейсом и «мозгом» приложения
(LLM-движок + инструменты). Подписывается на сообщения пользователя, разгружает их
в отдельный воркер, а сам остаётся тонким слоем управления.

> Логика модели (стрим + tool calls) вынесена в `LlmEngine`, а сами тулы — в отдельные
> файлы `src/Tools/`. `AgentSystem` — очень тонкий слой: подписка, очередь задач, воркер,
> сборка инструментов, координация с движком.

Пространство имён: `SHam::Systems`.

---

## Обзор

```
AgentSystem (final : System)
  Init(ctx)              → ChatStore → тулы → LLM-конфиг → MCP → LlmEngine → подписки → воркер
  Shutdown()             → стоп воркера → отписка
  └─ OnChatMessage(ev)   → очередь задач → воркер → HandleTask
     OnChatStop(ev)      → atomic-флаг «Стоп»
     WorkerLoop(st)      → ждёт задачу → HandleTask
     HandleTask(ev)      → save images → append user → Chat() → append assistant → Emit
└─ m_events, m_store, m_localTools, m_llmClient, m_mcpClients, m_worker...
```

### Роль в архитектуре

`AgentSystem` — главная ECS-система, регистрируемая **после** `ChatStore`, `HttpServer`,
`WebSocketServer`, но **до** `RagSystem`/`MemorySystem` (агенту нужен доступ к ним).
Собирает все инструменты (локальные + MCP + память) и передаёт их в `LlmEngine`
через фабрику `LlmEngineFactory::Create`.

---

## Методы

| Метод | Назначение |
|-------|------------|
| `bool Init(Core::SystemContext& ctx)` | Инициализация: ChatStore, тулы, LLM-конфиг, MCP, движок, подписки, воркер. |
| `void Shutdown()` | Останавливает воркер, отписывается от событий. |
| `void OnChatMessage(const ChatMessage& ev)` | Добавляет сообщение в очередь задач. |
| `void WorkerLoop(std::stop_token st)` | Цикл воркера: ждёт задачу под mutex → `HandleTask`. |
| `void HandleTask(const ChatMessage& ev)` | Обработка одного сообщения: сохранение картинок, запись в историю, вызов `Chat()`, события. |
| `void OnChatStop(const ChatStop& ev)` | Устанавливает atomic-флаг «Стоп» для текущего tool-loop. |

---

## Жизненный цикл

### `Init(ctx)`

Последовательность:

1. **ChatStore** — `ctx.systems.Get<ChatStore>()`. Если нет — ошибка, `return false`.
2. **Локальные тулы** — создаются как `shared_ptr<ITool>`:
   `ReadFile`, `EditFile`, `ListDir`, `WriteFile`, `DeleteFile`, `RunCommand`, `GitHub`,
   `Grep`, `FileGlobSearch`, `WebSearch` (с `core.web_search_api_key`), `BrowseWeb`.
   `RagTool` и `MemoryTool` добавляются **условно** (только если `RagSystem`/`MemorySystem`
   зарегистрированы).
3. **Конфиг LLM** — `EngineConfig` заполняется из конфига (`llm.*`): `enabled`, `backend`,
   `endpoint` (парсинг `base_url`), `apiKey`, `model`, `systemPrompt`, `timeoutSec`,
   параметры генерации (`temperature`, `topK`, `topP`, `minP`, `repeatPenalty`,
   `presencePenalty`, `frequencyPenalty`, `seed`, `repeatLastN`), `recentToolResultsFull`,
   `maxToolIterations`, `vision`, `nCtx`, `safetyMargin`.
4. **MCP** — если `mcp.enabled`:
   - Читает `mcp.servers` (строки-URL или объекты `{url, id}`).
   - Сгенерированные id из URL (`GenerateServerId`), с уникальным суффиксом при коллизиях.
   - Подключает каждый сервер (`Connect(sseUrl, id)`).
   - Агрегирует клиентов в `m_mcpClients`.
5. **Движок чат-модели** — `LlmEngineFactory::Create(config, tools, mcp, token)`.
   Тулы и MCP **перемещаются** в движок (ownership transfer).
   `SetStore(m_store)` — для чтения bytes картинок из истории.
   `SetHandlers(...)` — клиент публикует `ChatDelta`/`ChatToolCall`/`ChatToolResult` в `EventBus`.
6. **Подписки** — `Subscribe<ChatMessage>` → `OnChatMessage`, `Subscribe<ChatStop>` → `OnChatStop`.
7. **Воркер** — `std::jthread(WorkerLoop)`.

### `Shutdown()`

- Если воркер жив — `m_stopSource.request_stop()`, `notify_all()`, `m_worker.join()`.
- Отписка от `ChatMessage` и `ChatStop`.
- `m_events = nullptr`.

---

## Внутренние детали

### `OnChatMessage(ev)`

```cpp
{
    std::lock_guard lk(m_tasksMtx);
    m_tasks.push(ev);
}
m_tasksCv.notify_one();
```

Сообщение кладётся в очередь задач и будит воркер.

### `WorkerLoop(st)`

Классический wait-notify с mutex + condition_variable:

```cpp
while (!st.stop_requested()) {
    Events::ChatMessage task;
    {
        std::unique_lock lk(m_tasksMtx);
        m_tasksCv.wait(lk, [&] { return !m_tasks.empty() || st.stop_requested(); });
        if (st.stop_requested()) break;
        task = std::move(m_tasks.front());
        m_tasks.pop();
    }
    HandleTask(task);
}
```

Воркер обрабатывает задачи **по одному** (FIFO).

### `HandleTask(ev)`

Полная обработка одного сообщения:

1. **Картинки** — для каждого `data-URL` в `ev.images` сохраняет bytes на диск
   (`m_store->SaveAttachment`) и кладёт относительный путь в `attachments`.
2. **Запись user-сообщения** — `m_store->AppendMessage(chatId, "user", text, attachments)`.
3. **Авто-заголовок** — `m_store->AutoTitle(chatId, text)`.
4. **Сигнал «начал»** — `Emit<ChatDelta>` с пустым delta (создаёт живой пузырь в UI).
5. **История** — `m_store->Get(chatId)->messages`.
6. **Диагностика** — рост контекста между ходами (`histBytes`) и токены промпта
   относительно `n_ctx` (`ContextUsage`, для Usage widget).
7. **`Chat()`** — `m_llmClient->Chat(ev, history)` → `ThinkResult`.
8. **Запись assistant-сообщения** — если `!isError && !content.empty()`:
   `AppendAssistantMessage(chatId, content, reasoning)`.
9. **События** — `Emit<ChatResponse>` (итог) и `Emit<ChatListChanged>` (обновить UI).

> **Crash-safety:** tool-call'ы записывает сам `LlmClient` внутри tool-loop. Повторно
> писать их НЕ надо — это приводило к дублям `tool_call` в JSON.

### `OnChatStop(ev)`

Кнопка «Стоп» в UI:

```cpp
m_abortRequested.store(true, std::memory_order_relaxed);
if (m_llmClient) m_llmClient->SetAbort(m_abortRequested.load());
```

Устанавливает atomic-флаг, который воркер проверяет в `LlmClient` между шагами tool-loop.
**Агент НЕ выходит** — после обработки текущей задачи продолжает ловить новые сообщения.

---

## Членские переменные

| Поле | Тип | Назначение |
|------|-----|------------|
| `m_events` | `EventBus*` | шина событий (nullptr после Shutdown). |
| `m_subToken` | `EventBus::Token` | токен подписки на `ChatMessage`. |
| `m_stopToken` | `EventBus::Token` | токен подписки на `ChatStop`. |
| `m_store` | `ChatStore*` | доступ к хранилищу чатов. |
| `m_llmConfig` | `EngineConfig` | настройки LLM из конфига. |
| `m_localTools` | `vector<shared_ptr<ITool>>` | локальные инструменты. |
| `m_llmClient` | `unique_ptr<LlmEngine>` | движок чат-модели + MCP. |
| `m_mcpClients` | `vector<unique_ptr<McpClient>>` | MCP-клиенты. |
| `m_stopSource` | `stop_source` | управление воркером. |
| `m_abortRequested` | `atomic<bool>` | флаг «Стоп» для tool-loop. |
| `m_worker` | `jthread` | воркер задач. |
| `m_tasksMtx` | `mutex` | защита очереди задач. |
| `m_tasksCv` | `condition_variable` | ожидание задачи. |
| `m_tasks` | `queue<ChatMessage>` | очередь задач. |

---

## Пример: как сообщение проходит путь

```
UI (WebSocket) → Emit<ChatMessage>
        ↓
AgentSystem::OnChatMessage → m_tasks.push + notify
        ↓
WorkerLoop (jthread) → берёт задачу
        ↓
HandleTask → save images → append user → Emit<ChatDelta>
        ↓
LlmEngine::Chat → stream deltas (Emit<ChatDelta>)
               → tool calls (Emit<ChatToolCall>)
               → tool results (Emit<ChatToolResult>)
        ↓
append assistant → Emit<ChatResponse> + Emit<ChatListChanged>
        ↓
UI получает delta/tool/result/response → рисует пузырь
```

---

## Особенности

- **Тонкий слой:** вся «модель» в `LlmEngine`, тулы — в `Tools/`.
- **Однопоточная обработка:** воркер обрабатывает задачи по одному (FIFO).
- **Crash-safety:** tool-call'ы записывает `LlmClient`, а не `AgentSystem`.
- **Стоп — мягкий:** агент жив после «Стопа», ловит новые сообщения.
- **Conditional tools:** `RagTool`/`MemoryTool` — только если подсистема включена.
- **MSVC-хак:** тулы — члены класса (не локальный вектор в `Init`), потому что на MSVC
  14.44 локальный `vector<unique_ptr>` ломает сборку.

---

## Связанные классы

| Класс | Роль |
|-------|------|
| `Core::System` | базовый класс. |
| `Core::EventBus` | подписка/публикация событий. |
| `Core::SystemManager` | регистрация (`Add<AgentSystem>()`). |
| `Systems::ChatStore` | хранилище чатов, доступ к историям/картинкам. |
| `Llm::LlmEngine` | движок чат-модели (стрим + tool loop). |
| `Llm::LlmEngineFactory` | фабрика `Create(config, tools, mcp, token)`. |
| `Tools::ITool` | интерфейс инструментов. |
| `Tools::*` | конкретные тулы (ReadFile, EditFile, GitHub, WebSearch, RAG и т.д.). |
| `Systems::McpClient` | подключение MCP-серверов. |
| `Systems::MemorySystem` | долговременная память (условно). |
| `SHam::Rag::RagSystem` | RAG-система (условно). |
