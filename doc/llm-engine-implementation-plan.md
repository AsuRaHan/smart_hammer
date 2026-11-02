# План реализации LlmEngine (декомпозиция LlmClient)

**Ветка:** `feature/llm-engine-decomposition` (commit `97703ee`)
**Статус:** только `.h`-интерфейсы, `.cpp` не реализованы.
**Принцип:** `LlmClient` НЕ менять. Новый слой живёт параллельно, переключение через `llm.engine = "client" | "engine"`.
**Критерий верности:** на одном и том же входе `LlmClient` и `LlmEngine` должны генерировать **одинаковый** JSON-запрос.
**Namespace:** `SHam::Llm`

---

## Порядок реализации (снизу вверх)

Каждый слой должен быть тестируемым **без сети**, прежде чем двигаться выше.

### Слой 0 — проверка эталона
- Сверить эталонный JSON-запрос в `LlmClient::Chat` и `LlmClient::CountPromptTokens` (включая `BuildMessages`, помеченную «экспериментальная, не менять»).
- Завести эталонные тесты (fixture) — они станут «правдой» для `LlmEngine`.

### Слой 1 — протокол
1. **HttpTransport** (`HttpTransport.cpp`)
   - `PostJson` / `Get` — POST/GET JSON, сбор заголовков (`BuildHeaders`).
   - `PostJsonStream` — чанковый SSE-ответ.
   - Retry: экспоненциальная пауза на 5xx и таймаутах.
   - HTTPS: сейчас httplib без SSL-бэкенда разбирает URL, но обслужить не может — предусмотреть.
2. **OpenAiCompatBackend** (эталон-реализация)
   - `StreamChat` (SSE) + `CountTokens` + `ListModels` + `Name`.
   - Маппинг `tool_use` ⇄ `tool_calls`, извлечение `usage`.
3. **GenericHttpBackend** — всё из `Endpoint` (путь, заголовки, auth).
4. **AnthropicBackend** — `/v1/messages`, `x-api-key`, отдельный парсер `event: content_block_delta`.

### Слой 2 — подсистемы
5. **ContextBudget** (`BudgetMessage`, `ComputeBudget`, `ComputeStubMask`)
   - `BudgetMessage` намеренно дублирует часть `StoredMessage` — слой не зависит от `ChatStore`.
6. **MessageAssembler** (`AssembleMessages`, `BudgetResult`)
   - Конвертация `Chunk` ⇄ `StoredMessage` (`GetStoredMessage`, `ToStoredMessage`).
7. **SseParser** (`Feed`/`Finish`, `ToolCallAccumulator`, `ToOpenAiArray`)
   - Отдельный парсер для Anthropic-событий.
8. **ToolRegistry** (`ResolvedTool`, `BuildSpecs`, `Resolve`)
   - Локальные + MCP, префикс имени `server__tool`.
9. **ToolExecutor** (`Execute`, `IsLooping`, `ResetTurn`, `ToolStep`)
   - Обрезка результата до 20 КБ, детект зацикливания (`IsLooping`), `ResetTurn`.

### Слой 3 — оркестратор
10. **LlmEngine::Chat** — цикл итераций tool-call'ов, `GetUsage`, `GetChatHistory`.
11. **LlmEngineFactory** — `CreateBackend` по `EngineConfig`, `Create` движок.

### Слой 4 — интеграция
12. Конвертер `LlmConfig` → `EngineConfig`.
13. Флаг `llm.engine` в `AgentSystem` (актуализирован с origin/main `b220921`), переключение на `LlmEngine`.
14. Тесты переключения и совместимости.

---

## Слой 0 — ЭТАЛОН (проанализирован эталонный код `src/Systems/LlmClient.cpp`, 1072 стр, commit 97703ee)

Функции-референсы (BuildMessages помечена «экспериментальная, не менять»):
- **BuildContent** (прив. хелпер): text → строка; с url → `[{type:text},{type:image_url,image_url:{url}}]`.
- **ResolveImageUrls**: isCurrentTurn + vision → `input.images`; иначе attachments → data-URL через `m_store`, vision-guard.
- **BuildMessages** (прив, строки 238-471): system → `[{role:system}]`; STUB старых tool-результатов; budget/startIdx; hard-cap 80; откат до user/system (`kMaxRollback=20`).
  - stub: первые `kRecentToolResultsFull = max(0, recent_tool_results_full)` (дефолт 6) tool-сообщений остаются полными, дальше — заглушка `[tool result removed to save context: N bytes. Call the tool again...]`.
  - правило stub: **только** role=="tool", user/assistant НЕ трогаются.
  - `promptBudget`: `maxTokens = max(max_tokens>0?max_tokens:4096)`; `safety = safety_margin`; `if maxTokens>=ctxSize → ctxSize-safety` (ctxSize>safety?); иначе `ctxSize-maxTokens-safety` (≤0 → 1).
  - `systemAndTools`: sys_prompt.bytes + Σ(name+description+parameters.dump()) по всем specs.
  - `estimateMsgTokens`: stub-tool → `kStubMaxChars(240)/3 + 32`; иначе `content.len+reasoning.len + toolCalls.dump().bytes(если array) + 64(обвязка)` → `/3`.
  - loop while: всегда берём ≥1 последнее (текущий turn); break если `systemAndTools+accum+cost>budget`.
  - откат: до role user/system, ≤20.
  - hard cap: `history.size()-startIdx>80` → `startIdx=history.size()-80`.
  - сборка: user/system (multimodal если isCurrentTurn+vision, иначе `[image: имя]` для attachments); assistant → `content=nullptr` если пуст, `tool_calls=toolCalls`; tool → `{role,tool_call_id,content}` (stub → заглушка).
  - аварийный: если нет user-тура → push `{role:user, BuildContent(input.text, urls)}`.
- **BuildToolsArray**: `[{type:function, function:{name,description,parameters}}]`.
- **ExecuteToolCall**: `resolvedCallId = callId.empty() ? name : callId`; парсинг args; local tool, MCP через `name.find("__")` → `serverId__toolName`, обрезка 20 КБ (`... [Result truncated...]`).
- **ExecuteToolCallsForIteration**: `kMaxToolsPerIteration=5`, `kMaxRepeats=3` (loop-det на sig=name|arguments); assistant(content=iterContent, tool_calls=[{id,type:function,function:{name,arguments}}]); сохраняет в `ChatStore::AppendToolExchange` ТОЛЬКО текущую итерацию (iterSteps), `collected` — накопительный для ThinkResult.tools.
- **ConsumeSse**: SSE parse (data:, index, arguments строка/объект, usage.prompt_tokens/completion_tokens/total_tokens), delta.content/reasoning_content/reasoning.
- **Chat** (цикл итераций): `m_toolCallRepeats.clear()` РОВНО ОДИН РАЗ на turn (до цикла); body с temperature/top_k/top_p/min_p/repeat_penalty/presence_penalty/frequency_penalty/seed/repeat_last_n/max_tokens/stream_options{include_usage:true}; tools_array добавляется если не пуст.
- **CountPromptTokens**: POST `/v1/chat/completions` `max_tokens=1 stream=false` → `usage.prompt_tokens`.

**Статус .h-интерфейсов (готовы к переносу):** `LlmTypes.h` (ToolSpec, Chunk/ChunkKind, Request{model,systemPrompt,messages,tools,maxTokens,topK,topP,minP,repeatPenalty,presencePenalty,frequencyPenalty,seed,repeatLastN,stream}, TokenCount, Endpoint, StreamCallback), `ContextBudget.h` (BudgetMessage{role,content,reasoning,hasToolCalls,toolCallsBytes}, BudgetParams{nCtx,maxTokens,safetyMargin,recentToolResultsFull,systemPromptBytes,toolsSchemaBytes}, BudgetResult{startIndex,promptBudget,estimatedTokens,stubbedToolResults,maxTokensExceedsCtx}, ComputeBudget, ComputeStubMask), `MessageAssembler.h` (AssembleParams{systemPrompt,vision,currentImages,resolveAttachment}, `AssembleMessages(vector<BudgetMessage>,AssembleParams,BudgetResult)`→json), `SseParser.h` (ToolCallAccumulator{calls:map<int,ToolCallDelta>,ToOpenAiArray()}, SseParser{Feed,Finish}), `ToolRegistry.h` (ResolvedTool{Kind{Local,Mcp},handle,serverId,toolName}, ToolRegistry{BuildSpecs,Resolve,ServerIds,McpServersCount}), `ToolExecutor.h` (ToolStep, ToolExecutor{Execute,IsLooping,ResetTurn,kMaxToolResultBytes=20КБ}), `Backends/LlmBackend.h` (StreamChat,CountTokens,ListModels,Name), `Backends/OpenAiCompatBackend.h`, `Backends/GenericHttpBackend.h`, `Backends/AnthropicBackend.h`, `HttpTransport.h` (HttpResponse, HttpTransport{PostJson,PostJsonStream,Get,BuildHeaders,GetEndpoint}), `LlmEngine.h` (EngineConfig{backend,endpoint,model,apiKey,systemPrompt,timeoutSec,maxTokens=262144,temperature,topK,topP..penalties,seed,repeatLastN,maxToolIterations=30,vision,nCtx=262144,safetyMargin=4000,recentToolResultsFull=6}, LlmEngine{ThinkResult{content,reasoning,tools,isError},Chat,ToolSpecs,McpServersCount,ServerIds,GetUsage}), `LlmEngineFactory.h` (CreateBackend, Create).

### Обновлённый TODO-лист (из doc/llm-engine-decomposition.md)
- [ ] **Слой 0:** разбор эталона LlmClient, эталонные тесты
- [ ] **Слой 1:** бэкенды (тела, SSE, маппинг, usage, CountTokens)
- [ ] **Слой 2:** HttpTransport, ContextBudget, MessageAssembler, SseParser, ToolRegistry, ToolExecutor
- [ ] **Слой 3:** цикл итераций в Chat, GetUsage, фабрика
- [ ] **Слой 4:** конвертер конфига, флаг, переключение в AgentSystem, тесты
