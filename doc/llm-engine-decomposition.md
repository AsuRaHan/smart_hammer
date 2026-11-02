# Декомпозиция LlmClient → LlmEngine

Ветка: `feature/llm-engine-decomposition`
Статус: **прототипы интерфейсов готовы, реализации — нет.**

## Зачем

`src/Systems/LlmClient.cpp` — 43 КБ, `LlmClient.h` — 7.6 КБ. Внутри одного
класса склеено восемь разных ответственностей:

| Ответственность | Где сейчас | Строк |
|---|---|---|
| Парсинг URL | `ParseBaseUrl` | 27 |
| Подсчёт токенов (HTTP) | `CountPromptTokens` | 68 |
| Сборка контекста + тримминг | `BuildMessages` | 232 |
| Схема инструментов | `BuildToolsArray` | 15 |
| Диспетчер вызовов инструментов | `ExecuteToolCall` | 124 |
| Выполнение итерации | `ExecuteToolCallsForIteration` | 128 |
| Разбор SSE | `ConsumeSse` | 75 |
| Главный цикл | `Chat` | 135 |

Дополнительно: `LlmClient` жёстко зашит под OpenAI-схему
(`pathPrefix + "/v1/chat/completions"`, `Authorization: Bearer`), поэтому
подключить API с другими эндпоинтами невозможно без правки класса.

## Принципы

1. **`LlmClient` не удаляется и не меняется.** Новый `LlmEngine` живёт параллельно.
2. Слой `src/Llm/` не зависит от `Systems::ChatStore` — данные передаются
   через `BudgetMessage` и колбэк-резолвер вложений.
3. Формат API скрыт за `LlmBackend`. Наружу — четыре операции.
4. Каждый класс — маленький и тестируемый без сети.

## Структура

```
src/Llm/
├── LlmTypes.h              общие структуры: Chunk, Request, TokenCount, Endpoint
├── LlmBackend.h            контракт протокола
├── HttpTransport.h         единственное место с HTTP (httplib)
├── ContextBudget.h         расчёт бюджета контекста (чистая функция)
├── MessageAssembler.h      сборка массива сообщений
├── SseParser.h             разбор SSE → Chunk
├── ToolRegistry.h          реестр локальных + MCP инструментов
├── ToolExecutor.h          выполнение вызовов, обрезка, детект зацикливания
├── LlmEngine.h             оркестратор
├── LlmEngineFactory.h      сборка по конфигу
└── Backends/
    ├── OpenAiCompatBackend.h   llama.cpp, vLLM, Ollama, OpenRouter, Groq
    ├── GenericHttpBackend.h    произвольный HTTP-API (путь/заголовки/auth)
    └── AnthropicBackend.h      /v1/messages, x-api-key, свой SSE
```

## TODO: реализация

### Слой 1 — протокол
- [ ] `OpenAiCompatBackend` — порт тела запроса из `LlmClient::Chat` 1:1
      (`model`, `messages`, `tools`, `stream`, `max_tokens`, `temperature`,
      `top_k`, `top_p`, `min_p`, `repeat_penalty`, `presence_penalty`,
      `frequency_penalty`, `seed`)
- [ ] `OpenAiCompatBackend` — SSE: `data: {json}\n\n` + `data: [DONE]`
- [ ] `OpenAiCompatBackend` — `usage.prompt_tokens` из финального чанка
- [ ] `OpenAiCompatBackend::CountTokens` — POST `chatPath` с `max_tokens=1`,
      `stream=false`
- [ ] `GenericHttpBackend` — путь/заголовки/auth из `Endpoint`
- [ ] `GenericHttpBackend` — маппинг ответа (на старте как OpenAI)
- [ ] `AnthropicBackend` — `system` отдельным полем, `max_tokens` обязателен
- [ ] `AnthropicBackend` — парсер SSE-событий (`content_block_delta` и др.)
- [ ] `AnthropicBackend` — маппинг `tool_use` ⇄ `tool_calls`
- [ ] `AnthropicBackend` — `usage.input_tokens` / `output_tokens`

### Слой 2 — подсистемы
- [ ] `HttpTransport` — вынести httplib-логику из `CountPromptTokens` и `Chat`
- [ ] `HttpTransport` — retry с экспоненциальной паузой на 5xx/таймаутах
- [ ] `HttpTransport` — https (сейчас `ParseBaseUrl` его разбирает, но httplib
      без SSL-бэкенда не обслужит)
- [ ] `ContextBudget` — перенести расчёт 1:1, сохранив warn-сообщения
- [ ] `ContextBudget` — вынести константы (`kBytesPerToken`, `kStubMaxChars`,
      `kHardMaxMessages`, `kMaxRollback`) в конфиг
- [ ] `MessageAssembler` — перенести 1:1
- [ ] `MessageAssembler` — вынести `BuildContent` (text + image_url) в хелпер
- [ ] `SseParser` — перенести `ConsumeSse` + `SseAccumulator` 1:1
- [ ] `ToolRegistry` — резолв имени (`serverId__toolName`) без смены нейминга
- [ ] `ToolRegistry::BuildSpecs` — собрать `ToolSpec` (сейчас в конструкторе)
- [ ] `ToolExecutor` — перенести `ExecuteToolCall` 1:1
- [ ] `ToolExecutor` — счётчик зацикливания + `ResetTurn()`

### Слой 3 — оркестратор
- [ ] `LlmEngine::Chat` — перенести цикл итераций tool-call'ов
- [ ] `LlmEngine::Chat` — сохранить `ThinkResult {content, reasoning, tools, isError}`
- [ ] `LlmEngine::GetUsage` — давать тот же результат, что `LlmClient`
- [ ] `LlmEngineFactory` — выбор бэкенда по `EngineConfig::backend`
- [ ] `LlmEngineFactory` — неизвестный backend → fallback `"openai"` + warn

### Слой 4 — интеграция
- [ ] Конвертер `Systems::LlmConfig` → `Llm::EngineConfig`
- [ ] Флаг в конфиге: `llm.engine = "client" | "engine"` (по умолчанию `client`)
- [ ] `AgentSystem` — переключение создания `LlmClient`/`LlmEngine` по флагу
- [ ] Тест: **одинаковый JSON запроса** у `LlmClient` и `LlmEngine` на одном входе
- [ ] Тест: одинаковый `ThinkResult` на фикстуре с tool-call'ами
- [ ] Тест: одинаковый `GetUsage` на фикстуре

## Открытые вопросы

1. `GenericHttpBackend` — достаточно конфигурируемого бэкенда, или нужны
   явные классы под конкретные API (Anthropic/Gemini/...)? Сейчас заложены
   оба: `GenericHttpBackend` + `AnthropicBackend`.
2. Переключать ли `AgentSystem` на `LlmEngine` в этой же ветке, или оставить
   `LlmClient` основным, а `LlmEngine` включить флагом? Предлагается флаг —
   откат тривиален.

## Важно

Над `LlmClient::BuildMessages` в коде стоит пометка «экспериментальная, не
удалять не менять». Соответствующая логика переносится **как есть**, без
переписывания.
