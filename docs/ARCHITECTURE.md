# ARCHITECTURE.md — внутренняя архитектура Smart Hammer

Smart Hammer — это автономный агент на C++, построенный вокруг единого LLM-движка,
динамической системы инструментов и гибридной памяти. Ядро — это набор «систем»
(`System`), объединённых `SystemManager` и связанных через `EventBus`. Логика модели
(стриминг, tool-calls, контроль контекста) вынесена в отдельный `LlmEngine`, а
`AgentSystem` работает как тонкий координатор.

---

## 1. Общая схема работы

Поток от нажатия «Отправить» в браузере до ответа модели:

```
[браузер] --WS--> WebSocketServer --Emit(ChatMessage)--> EventBus
                                                    |
[браукер] <---WS--- WebSocketServer <--Emit(ChatDelta/Response)---
                                                    |
AgentSystem::WorkerLoop (jthread)
   |  1. сохранить вложения (SaveAttachment)
   |  2. ChatStore::AppendMessage (user)
   |  3. AutoTitle + ChatUsage (ContextBudget)
   |  4. LlmEngine::Chat(history, tools)  <-- основной пайплайн
   |      - MessageAssembler собирает сообщения
   |      - LoopDetector / ContextBudget / автопинок
   |      - стрим через SseParser, tool-calls, ExecuteToolCalls
   |  5. ChatStore::AppendAssistantMessage
   |  6. Emit(ChatResponse, ChatListChanged)
   |
EventBus подписчики: WebSocketServer (-> кадры assistant_delta/assistant),
                       HttpServer (/api/chats/:id/messages), фронт.
```

### Разделение ответственности

- **`Application`** (`src/Core/Application.{h,cpp}`) — точка входа, фиксированный
  realtime-цикл (`Tick` + `Render`), управляет жизненным циклом.
- **`SystemManager`** (`src/Core/SystemManager.{h,cpp}`) — реестр систем, инжект
  `SystemContext` (config, events, systems, workingDir) в каждую систему.
- **`AgentSystem`** (`src/Systems/AgentSystem.{h,cpp}`) — тонкий координатор:
  очередь задач, воркер-поток, хранение состояния, привязка хендлеров. Вся тяжёлая
  логика модели — в `LlmEngine`.
- **`LlmEngine`** (`src/Llm/LlmEngine.{h,cpp}`) — оркестратор модели: сборка запроса,
  стриминг, tool-calls, контроль петли и бюджета.
- **`EventBus`** (`src/Core/EventBus.{h,cpp}`) — асинхронная шина событий
  (emit на любом потоке, dispatch на главном).
- **`ChatStore`** (`src/Systems/ChatStore.{h,cpp}`) — персистентное хранилище чатов.

### Почему тонкий координатор + движок

`AgentSystem` не знает, как работает конкретная модель. Он только: принимает текст,
кладёт в очередь, вызывает `m_llmClient->Chat(...)`, сохраняет ответ, эмитит события.
Это позволяет менять бэкенд (`openai` / `anthropic` / `generic` / llama-server)
без переписывания логики агента.

---

## 2. LLM-пайплайн

### 2.1. Создание движка

`LlmEngineFactory::Create(cfg, tools, mcpClients, stop)` выбирает бэкенд по
`EngineConfig::backend`:

- `"openai"` (дефолт) → `OpenAiCompatBackend` (`/v1/chat/completions` + Bearer).
- `"anthropic"` → `AnthropicBackend` (`/v1/messages`, `x-api-key`).
- `"generic"` → `GenericHttpBackend` (произвольный `Endpoint`).
- неизвестный → fallback на `"openai"` + предупреждение в лог.

Отдельного `Init/Shutdown` у `LlmEngine` нет — объект создаётся через фабрику и
живёт столько, сколько живёт `AgentSystem`. Отмена хода — через `SetAbort` /
`stop_token`.

### 2.2. Сборка сообщений — `MessageAssembler`

`MessageAssembler::AssembleMessages(history, params, budget)` собирает канонический
OpenAI-массив сообщений:

- **System** — только в начале, если `params.systemPrompt` не пуст.
- **История** — с `startIndex` по `history.size()`:
  - `user`/`system` — для текущего хода (`i+1 == history.size()`) и `params.vision`
    вложения отдаются как multimodal (`[{type:text}, {type:image_url}]`); иначе
    дописываются как текст `[image: имя]`.
  - `assistant` — `content: null`, если пусто; `+ tool_calls`, если есть.
  - `tool` — `tool_call_id` + stub-заглушка (см. 2.4).
- **Гарантия user** — если в результате нет `user`, добирается пустой
  `{{"role","user"}, {"content", ...}}`.

`AssembleParams` несёт `systemPrompt`, `vision`, `currentImages` и лямбду
`resolveAttachment` (строится в `LlmEngine::BuildRequest` через
`m_store->DataUrlForPath`).

### 2.3. Контроль контекста — `ContextBudget`

`ContextBudget::ComputeBudget(history, params)` — чистая функция без сети/JSON:

- **Бюджет:** `promptBudget = maxTokens >= nCtx ? nCtx - safety : nCtx - maxTokens - safety`
  (`safetyMargin = 4000`).
- **Оценка токенов** (`estimateMsgTokens`): `bytes = content + reasoning + toolCalls + 64`,
  делится на `kBytesPerToken = 3`.
- **Stub tool-результатов** (`ComputeStubMask`): все `tool`-сообщения за пределами
  `recentToolResultsFull = 6` сжимаются в заглушку
  `[tool result removed to save context: N bytes. Call the tool again if you need this data.]`.
- **Откат истории** — движется `startIdx` назад, пока `systemAndTools + accumulated > promptBudget`
  (стоп на границе user/system). Лимиты: `kMaxRollback = 20`, `kHardMaxMessages = 80`.

Результат `BudgetResult`: `startIndex`, `promptBudget`, `estimatedTokens`,
`stubbedToolResults`, `maxTokensExceedsCtx`, `stubTool`.

В `LlmEngine::BuildRequest` строится `BudgetParams` из конфига, вызывается
`ComputeBudget`, затем `AssembleMessages(budgetHistory, assembleParams, budget)`.

### 2.4. Стриминг — `SseParser`

`OpenAiCompatBackend::StreamChat` → `HttpTransport::PostJsonStream` → callback
`receiver` → `parser.Feed(chunk, cb)` → `cb` (`StreamCallback`) в `LlmEngine::Chat`.

`SseParser::Feed` разбивает буфер по `\n`:

- строки без `data:` и пустые пропускаются;
- `payload = line.substr(5)`, обрезается лидирующий пробел;
- `[DONE]` → пропускается;
- `usage` → `Chunk{kind=Usage, usage}`;
- `delta.content` → `Chunk{kind=Content, text}`;
- `delta.reasoning_content` **или** `delta.reasoning` → `Chunk{kind=Reasoning, text}`;
- `delta.tool_calls[]` → для каждого `tc`: индекс, `id`, `function.name`,
  `function.arguments` (склеивает строки/объекты/массивы) → `Chunk{kind=ToolCall}`;
- `finish_reason` (строка) и `!m_done` → `Chunk{kind=Done}`.

`ChunkKind` (`LlmTypes.h`): `Content`, `Reasoning`, `ToolCall`, `Usage`, `Done`, `Error`.
`Error` → `stopped=true; return false` (поток закрывается).
`SseParser::Finish(emit)` — финальный flush; если `m_done` уже true (например, «Стоп»
до `[DONE]`) — ничего не эмитит.

### 2.5. `LoopDetector`

`LoopDetector::feed(chunk)` накапливает нормализованный буфер (`Normalize`: lowercased,
пунктуация/пробелы схлопываются, UTF-8 ≥0x80 и `\n` сохраняются — критично для кириллицы).
Анализ начинается при `m_buffer.size() >= 160`.

Четыре проверки:

1. `checkCharSpam` — 20+ одинаковых символов подряд (кроме пробела).
2. `checkBlockRepeat` — повтор блоков `(60,6)`, `(120,4)`, `(250,3)`; сдвиги 0/16/32…80.
   Ослаблено для 9B-рассуждений.
3. `checkLineRepeat` — ≥3 одинаковые строки длиной ≥12 (окно 8 линий).
4. `checkWordNgram` — повтор n-грамм слов `(6,7)`, `(8,4)` в окне 120 слов.

При срабатывании `m_looping=true`, `feed` прекращает работу. В `LlmEngine::Chat`:
`if (loopDetectorEnabled && m_loopDetector.is_looping())` → `stopped=true;
stopReason=StopReason::Loop; return false` → обрыв стрима.

### 2.6. Автопинок (auto-kick)

В коде **нет keepalive-пингов** к LLM-серверу (ни `ping`, ни `keepalive`, ни таймера
`std::chrono` нигде нет). Термин «автопинок» в проекте означает **auto-kick** —
механизм внутри `LlmEngine::Chat`, срабатывающий при зацикливании в reasoning:

- до `kMaxAutoKicks = 4`;
- с 2-й попытки чистит 2 последних сообщения (автопинок + ответ модели);
- эскалирует сэмплинг: `temperature → 0.1`, `repeatPenalty → 1.25`,
  `presencePenalty → 0.5`;
- дописывает kick-сообщения;
- после 4 срабатываний подряд → `isError=true`, «модель не смогла выйти из петли».

`reset()` — сброс буфера (вызывается после автопинка/итерации).

### 2.7. Инструменты в LLM

- **Схемы:** `ToolRegistry::BuildSpecs()` → `vector<ToolSpec>` (name, description,
  parameters). Для MCP-тулов имя с префиксом `<serverId>__<toolName>`
  (`kNamespaceSep = "__"`).
- **OpenAI-формат:** `{type:function, function:{name, description, parameters}}`
  (`OpenAiCompatBackend::BuildBody`). `request.tools = m_registry.BuildSpecs()`.
- **Вызовы:** `LlmEngine::ExecuteToolCallsForIteration` — ограничение
  `kMaxToolsPerIteration = 5` на итерацию; резолвит локальный
  (`tool->execute(argsJson)`) или MCP (`target->CallTool(name, argsJson)`);
  результаты → tool-сообщения `{role:tool, tool_call_id, content}`.
- **Рекурсия:** цикл итераций в `Chat`, `maxToolIterations = 1000`.
- **Автокоррекция ошибок:** если результат начинается с `Error:` — дописывается
  подсказка в тело tool-сообщения (не как system в середину — иначе Ollama/llama.cpp
  падает с HTTP 500). Для `bad JSON arguments` и `old_string not found` — специфичные советы.
- **Безопасность:** результат обрезается до `kMaxToolResultBytes = 20*1024`;
  `ToolExecutor::IsLooping(name, arguments)` — защита от зацикливания вызова
  (`kMaxRepeats = 300`); `m_abort`/`stop_token` — прерывание хода.

`ToolExecutor` эмитит `Events::ChatToolCall` и `Events::ChatToolResult`.

---

## 3. Гибридная память

### 3.1. RAG — индекс проекта (`src/Rag/RagSystem.{h,cpp}`)

`RagSystem` индексирует **файлы проекта** (код/документация) для семантического поиска.
Монолитный класс (не связан с `Memory` по коду).

- **Чанкинг:** tree-sitter парсинг по синтаксису (`tree_sitter_cpp()` для `.cpp/.c/.h`, `tree_sitter_javascript()` для `.js/.mjs/.cjs`,
  иначе markdown), `chunk_size=1000`, `overlap=150`, `min=80`.
- **HNSW:** `hnswlib::HierarchicalNSW<float>` с `InnerProductSpace`
  (`M=16`, `ef_construction=200`, `ef_search=64`). L2-норм вектора = косинус.
- **Ленивая инициализация:** HNSW создаётся при первом `addPoint`, `hnsw_max_elements_`
  растёт при переполнении.
- **Индексация:** `index_directory()`/`index_project()` — рекурсивный обход с фильтрами
  `include_ext`/`include_globs`/`exclude_globs`, инкрементальная проверка по mtime+size
  (`file_changed`), `remove_document_locked` + `rebuild_hnsw_locked` только при
  реальных изменениях. Одна пересборка HNSW за проход.
- **Эмбеддеры:** `EmbedderMode{kRemote, kNone}`. `kRemote` — HTTP POST к
  Ollama/OpenAI-совместимому эндпоинту (`default http://127.0.0.1:11434/v1`,
  модель `nomic-embed-text`). `kNone` — детерминированный хэшированный фолбэк
  (`v[hash % 384] = 1.0f`).
- **Регистрация:** в `Application.cpp` — **комментарий** (сейчас не активна,
  `RagConfig.enabled` дефолт `false`).

### 3.2. Долгосрочная память — заметки агента (`src/Memory/`)

`MemoryFacade` (`IMemory`) — фасад, координирующий 6 компонентов через DIP:

- `IMemoryStorage` → `AppendOnlyStorage` (хранение);
- `IMemoryIndex` → `HnswIndex` (поиск);
- `IMemoryLinker` (`MemoryLinker`) — граф связей (references/dependencies/required_by);
- `ICategorizer` (`AutoCategorizer`) — автокатегоризация + теги;
- `ILifecycleManager` (`MemoryLifecycle`) — статус/приоритет/жизненный цикл;
- `IEmbeddingProvider` → `RemoteEmbeddingProvider` / `NullEmbeddingProvider`.

**`remember()`:** категоризация → embedding (если провайдер доступен) →
`storage_->append(rec)` → `index_->add(id, embedding, text, cat)` →
`lifecycle_->track(id); lifecycle_->apply_from(rec)`.

**`recall()`:** `ensure_loaded()` → `index_->search(query_embedding, query, top_k,
category)` → `hits_to_id` → `storage_->get(id)`.

`MemorySystem` — `Core::System`, `Name()=="memory"`, `Init()` возвращает
`m_memory != nullptr`, в `Shutdown()` вызывает `m_memory->save()`. Активна через
`memory.enabled`.

### 3.3. Хранение — `AppendOnlyStorage` (`src/Memory/storage/AppendOnlyStorage.{h,cpp}`)

Формат файла `memory.bin`:

- заголовок `FileHeader` (magic `0x4D544D31` = 'MTM1', version=1, `record_count`,
  `next_id`);
- записи: байт alive-флага (1=жив), `uint32` длина JSON, затем JSON; эмбеддинг в
  base64 (`storage/Base64.h/.cpp` — float[] в JSON хранить нельзя).

Как работает:

- `append()` — `id = next_id_++`. Если файл «свежий» (отсутствует/без заголовка) →
  `rewrite_all_locked()` (перезапись целиком — лечит отсутствие файла). Иначе →
  инкрементальный append (`std::ofstream(..., std::ios::app)`).
- `update()` — меняет `records_[idx]`, затем `rewrite_all_locked()`.
- `remove()` — вырезает из `records_`, перестраивает `id_to_index_`,
  `rewrite_all_locked()` (мягкое, но физическое удаление).
- `load()` — читает заголовок, подсчитывает `physical_records_`, живые → `records_` +
  `id_to_index_`.
- `compact()` = `rewrite_all_locked()`.

В памяти: `vector<Record> records_`,
`unordered_map<MemoryId, size_t> id_to_index_`, `MemoryId next_id_`,
`size_t physical_records_`.

Потокобезопасность — защита на уровне `MemoryFacade` (`recursive_mutex mutex_`,
`lock_guard` в `remember/forget/...`). `rewrite_all_locked()` — «locked» означает
«вызывается держателем `mutex_`». Атомарная замена файла через `tmp` + `rename`
(Windows-фолбэк: remove + rename).

### 3.4. Гибридный поиск — HNSW + ключевые слова

Оба слоя (`RagSystem::search` и `HnswIndex::search`) объединяют два источника:

- **HNSW** — `searchKnn(q_emb, k)`, `k = min(top_k*4, 64)`; `score = 1.0 - dist`
  (InnerProductSpace: distance = 1 − cos).
- **Лексический** — инвертный индекс токенов (`keyword_docs_` / `keyword_index_`);
  для каждого кандидата считает совпадения токенов запроса.
- **Ранжирование:** `score = semantic_score + kw * keyword_weight`
  (`keyword_weight = 0.15` в RAG, `0.30` в Memory); сортировка `std::sort`, берёт top_k.

Ленивая инициализация: `dim=0` → init по первому embedding (`ensure_initialized`).
Если HNSW не готов или dim не совпадает — линейный перебор.

### 3.5. Кэш эмбеддингов

- **Ключ:** `std::to_string(hash_string(text))` (FNV-1a).
- **Логика:** hash → lookup в `unordered_map<string, vector<float>>`.
- **TTL:** нет срока жизни (хранится до превышения лимита).
- **Очистка:** LRU-стиль — при `size() > 1024` удаляется `embed_cache_.begin()`.

### 3.6. Отношения RAG ↔ Memory

Нет прямой связи в коде. Оба — независимые реализации одного паттерна
(append-only storage + HNSW + keyword + hybrid search + tree-sitter chunking).
`RagSystem` индексирует файлы проекта; `MemoryFacade` — заметки агента. Разные
конфиги, разные директории, разные инструменты.

---

## 4. Потокобезопасность и шина событий

### 4.1. `EventBus` (`src/Core/EventBus.{h,cpp}`)

Архитектура: события кладутся из любого потока (`Emit<T>`), хендлеры выполняются на
главном (`Dispatch`).

- **`Emit<T>(event)`** — создаёт `QueuedEvent{ type_index(typeid(T)),
  make_shared<T>(move(event)) }`, толкает в `m_queue` (lock `m_queueMutex`).
- **`Dispatch()`** — под коротким локом `local.swap(m_queue)`; для каждого события
  снимает **снэпшот** подписчиков (lock `m_subMutex`), затем вызывает хендлеры по
  снэпшоту — хендлер может подписаться/отписаться без поломки итерации.
- **`Subscribe(handler)`** — `Token = atomic_fetch_add(m_nextToken)`; лямба-обёртка
  `[](const void* e){ h(*static_cast<const T*>(e)); }`; push в
  `m_subs[type_index(typeid(T))]`.
- **`Unsubscribe(token)`** — `std::erase_if` по vec каждого type_index.

Потокобезопасность: `m_subMutex`, `m_queueMutex`, `std::atomic<Token> m_nextToken{1}`.

### 4.2. События (`src/Events/ChatEvents.h`, namespace `SHam::Events`)

`ChatMessage`, `ChatDelta`, `ChatToolCall`, `ChatToolResult`, `ChatResponse`,
`ChatListChanged`, `ChatUsage`, `ChatStop`.

- `ChatMessage` — `clientId`, `chatId`, `text`, `images`.
- `ChatDelta` — `clientId`, `chatId`, `text`, `kind` (`content`/`reasoning`).
- `ChatToolCall`/`ChatToolResult` — `callId`, `name`, `result`, `isError`.
- `ChatUsage` — `n_ctx`, `used`, `pct`, `ok`.
- `ChatResponse`/`ChatListChanged` — финальные маркеры хода/списка.

Все несут `clientId`, `chatId`.

### 4.3. Поток событий

1. Браузер: `ws.send({type:"chat", payload:{chatId, text, images}})`.
2. `WebSocketServer::OnClientMessage` → `Emit(ChatMessage)`.
3. `Application::Tick` → `m_events.Dispatch()` → `AgentSystem::HandleTask`.
4. `LlmEngine::Chat` эмитит `ChatDelta` (тики), `ChatToolCall`/`ChatToolResult`
   (в ToolExecutor), `ChatUsage`, `ChatResponse`, `ChatListChanged`.
5. `WebSocketServer` конвертирует в кадры `assistant_delta`/`assistant`/`usage` и
   `Enqueue`-ит в очередь клиента (soft-cap `kMaxOutgoing=1000`).
6. `HttpServer` отдаёт те же данные по REST (`/api/chats/:id/messages`).

### 4.4. `Application` и `SystemManager`

`Application` конструирует связку: `EventBus m_events` (value),
`m_config = make_unique<Config>(ExeDir/config.json)`, `m_workingDir` (value),
`m_systems = make_unique<SystemManager>(*m_config, m_events, m_workingDir)`.

`SystemManager` получает `Config&`, `EventBus&`, `WorkingDirectory&` в конструкторе.
`InitAll()` создаёт `SystemContext{ m_config, m_events, *this, m_workingDir }` и
инжектит в каждую систему (`Init(SystemContext&)`). При провале — откат
`Shutdown()` у всех, инициализированных до провалившейся.

`Tick(dt)` сначала `m_events.Dispatch()`, затем `m_systems->TickAll(dt)`.
`ShutdownAll()` — в обратном порядке.

---

## 5. Ядро: Application, SystemManager, Config, WorkingDirectory

### 5.1. `Application` (`src/Core/Application.{h,cpp}`)

- `explicit Application(std::vector<std::string> args = {})` — берёт argv, ничего не
  инициализирует. Некопируемый (`unique_ptr`).
- **`Init()`**:
  1. `ParseCommandLine(args)` — positional-папка или `-wd`/`--working-directory`,
     при наличии переключает CWD (`m_workingDir.Set(...)`, приоритет над конфигом).
  2. `m_config = make_unique<Config>(ExeDir/config.json)`, `m_config->Load()`
     (false = провал).
  3. `Core::Log::Init(...)`.
  4. `m_workingDir.ApplyFromConfigJson(m_config->Raw(), m_config->Home())`.
  5. читает `realtime.tick_hz` / `realtime.max_frame_ms` → `kFixedDt`, `kMaxFrameTime`.
  6. создаёт `SystemManager`, регистрирует системы: `ChatStore`, `HttpServer`,
     `WebSocketServer`, затем `AgentSystem`; при `memory.enabled`/`rag.enabled` —
     `MemorySystem`/`RagSystem` (до AgentSystem, т.к. агенту нужны тулы).
  7. `m_systems->InitAll()` (критично).
  8. `m_running=true`, `m_initialized=true`.
- **`Run()`** — если не инициализирован → возврат 1. Иначе фиксированный realtime-цикл
  с аккумулятором dt (лимит `kMaxFrameTime`), вызывает `Tick()` и `Render()`.
- **`Shutdown()`** — `m_systems->ShutdownAll()`, `m_running=false`,
  `m_initialized=false`.
- Аксессоры: `GetConfig()`, `Events()`, `Systems()`, `WorkingDir()`.

### 5.2. `SystemManager` (`src/Core/SystemManager.{h,cpp}`, `System.h`)

- Хранение: `vector<unique_ptr<System>> m_systems` (`System` — `src/Core/System.h`).
- **`Add<T>(args...)`** — `static_assert(std::is_base_of_v<System, T>)`;
  `make_unique<T>(...)`, сохраняет raw-ссылку, толкает unique_ptr, возвращает `T&`.
- **`Get<T>()`** — линейный проход с `dynamic_cast<T*>` → `T*` (или nullptr).
- **`SystemContext`** (`System.h`): `Config& config`, `EventBus& events`,
  `SystemManager& systems`, `WorkingDirectory& workingDirectory`.
- **`InitAll()`** — создаёт `SystemContext`, итерирует системы в порядке регистрации,
  вызывает `sys->Init(ctx)`; при провале — откат `Shutdown()` (обратный проход).
- **`TickAll(dt)`** — по порядку; **`ShutdownAll()`** — в обратном порядке (rbegin).
- `System` — чистый виртуал (`~System()`), некопируемый; `virtual std::string_view
  Name()`, `virtual bool Init(SystemContext&)` (false = провал),
  `virtual void Shutdown()`, `virtual void Tick(double dt)`.

### 5.3. `Config` (`src/Core/Config.{h,cpp}`)

Дерево `nlohmann::json m_data` + `std::recursive_mutex m_mtx` (mutable, т.к. методы
const, но управляют состоянием — потокобезопасность между HTTP-эндпоинтами и воркером).
Поля: `m_path`, `m_home` (exe dir).

- **`Config(path)`** — `m_home = Platform::ExecutableDir()`, затем `ApplyDefaults()`
  (встраивает заводские значения секций `app`, `core`, `http`, `tools`, `ssh`, `llm`,
  `log`, `memory`, `rag`, `mcp`, `realtime`, `storage`, `ws`).
- **`Load()`** — если файла нет → `Save()` с дефолтами. Иначе читает через ifstream,
  `m_data.merge_patch(fileData)` (RFC 7396: объекты мержатся рекурсивно, примитивы/
  массивы заменяются), затем `Save()` (новые дефолты попадут в файл).
- **`Save()`** — создаёт родительские директории, `out << m_data.dump(4) << '\n'`.
- **`Get<T>(key, default)`** — `Find(key)` по точечному пути (разделитель `.`);
  если найден — `node->get<T>()` (тип-ошибка → warn + default); иначе пишет default
  через `Resolve(key)` и возвращает его.
- **`Set(key, value)`** / **`Has(key)`** (const) / **`Raw()`** (прямой доступ к `m_data`).
- **`Reset()`** — `ApplyDefaults()` (обёртка для `/api/config/reset`).

Захват по ссылке: `SystemContext` передаёт `Config&` в `SystemManager` → `InitAll` →
`SystemContext{ m_config, ... }`, поэтому системы читают актуальное дерево. В
`Application::Init` — `m_config->Get(...)` прямо из `m_config`.

### 5.4. `WorkingDirectory` (`src/Core/WorkingDirectory.{h,cpp}`)

Два уровня: `ExeDir()` («дом» = папка с exe, стабилен) и `CurrentDir()` =
`std::filesystem::current_path()` (изменяем CWD агента).

- **`ExeDir()`** — `Platform::ExecutableDir()`.
- **`CurrentDir()`** — `std::filesystem::current_path()`.
- **`HomeRelToCurrent()`** — `absolute(ExeDir()).lexically_relative(current_path())`
  (пусто, если в доме).
- **`Set(target, home)`** — пустой target → `SetCurrentDirectoryW(home)` (сброс в дом).
  Иначе: UTF-8 → wstring (`Utf8ToWide`, CP_UTF8), `home/target` → `lexically_normal()`,
  проверка `create_directories` + `is_directory`, затем
  `SetCurrentDirectoryW(abs.wstring())`. Возвращает false при пустом target-пути, ошибке
  создания, не-директории, выходе за пределы дома (содержит `..`), провале
  `SetCurrentDirectoryW`.
- **`ApplyFromConfigJson(json, home)`** — читает `app.working_directory` из дерева и
  вызывает `Set(...)`.
- **`ApplyFromConfig(home)`** — читает `config.json` с диска (home/), извлекает
  `app.working_directory`, создаёт директорию, `Set(...)`.
- **`ToUtf8()`** — `PathToUtf8(CurrentDir())` (u8string → UTF-8). Отдаётся через API.

**Важно:** путь конфига всегда относительно `ExeDir` (не CWD), чтобы конфиг/чаты/логи/
веб-интерфейс не терялись при смене рабочей директории агента.
