# Фича: Динамические инструменты (permission-gating)

Цель — управляемое включение/выключение набора инструментов, а не «всё всегда
включено». Не «режим под настроением модели», а устойчивое управление:

1. **Экономия токенов** — в агент-лупе в промпт уходят только включённые схемы,
   а не все ~23 инструмента на каждом forward.
2. **Permission-gating** — запрет опасных тулов (RunCommand, DeleteFile, ...)
   для определённых прав/контекста сессии.
3. Повторяет уже отработанный паттерн DelegateTaskTool.

---

## Архитектура (факт-карта, проверена 2026-12-10)

### Где живёт набор инструментов
- `m_localTools` — `std::vector<std::shared_ptr<ITool>>` (shared_ptr, член
  класса). Заполняется в `AgentSystem::Init()` (`AgentSystem.cpp:59-86`).
  - shared_ptr, а не unique_ptr — MSVC 14.44 (VS Build Tools 2022) не пропускает
    локальный `std::vector<unique_ptr>` через `vector(initializer_list)`.
- Тулы эмулсируются в конструкторе `AgentSystem` (`m_localTools = {}`),
  наполняются в `Init`.

### Где схем инструментов уходят в промпт (болевая точка)
- `LlmEngine::BuildRequest()` (`LlmEngine.cpp:302`):
  `request.tools = m_registry.BuildSpecs();` — **всё** на каждом forward.
- `ToolRegistry::BuildSpecs()` (`ToolRegistry.cpp`) собирает из `m_registry.m_tools`
  JSON-схему `getParameters()` каждого тула. Это то, что растёт с набором тулов.

### Как подагент получает поднабор (рабочий паттерн, НЕ МУТИТЬ)
- Субагент уже полностью изолирован: в воркере рекурсии (`AgentSystem.cpp:208-217`)
  создаётся его собственный набор `subTools` и свой `LlmEngineFactory::Create`
  (свой ToolRegistry). Родительского `m_registry` у субагента нет.
  ```cpp
  auto toolsForSubAgent = m_localTools;          // копия
  m_localTools.push_back(std::make_shared<DelegateTaskTool>(
      m_llmConfig, std::move(toolsForSubAgent), m_events, token,
      &m_activeClientId, &m_activeChatId));
  m_llmClient = SHam::Llm::LlmEngineFactory::Create(m_llmConfig,
      std::move(m_localTools), std::move(m_mcpClients), token);
  ```
- `DelegateTaskTool(baseConfig, sharedTools, events, stopToken, clientId, chatId)`:
  - в `execute()` копирует `m_sharedTools` в `subTools`, **выбрасывая себя**
    (`getName() != getName()` — защита от рекурсии);
  - `subEngine = LlmEngineFactory::Create(subCfg, move(subTools), {}, stopToken)`;
    subCfg.temperature = min(..., 0.35), vision=false, maxToolIterations=maxSteps.
  - пробрасывает в EventBus только tool-события с пометкой `subagent:<name>`
    (ChatDelta подавенту не пробрасывает, подагент без ChatStore).
  - **Вывод по фидбеку 2026-12-10**: изоляция субагента — уже факт, мутить не надо.

### Единая точка входа для набора инструментов
- `LlmEngineFactory::Create(config, tools, mcpClients, stopToken)` — единственный
  конструктор, куда передаётся набор инструментов.

### EngineConfig
`LlmEngine.h:31` — уже есть поля для лимитов:
`maxToolIterations, loopDetectorEnabled, maxReasoningChars, ...`.
Возможно, туда же (или в новый struct) добавить flags permission-gating.

### Конфиг
- Init() читает конфиг через `ctx.config.Get<...>("llm.xxx", default)`.
  `max_tool_iterations=1000, loop_detector_enabled=true, max_reasoning_chars=6000`.
- `config.json` задаёт `llm.*`.

---

## План действий

### Этап 0 — Решение: «что значит динамический» (ПРИНЯТО)
- **не** «режим под настроением модели»;
- **да** управляемое включение/выключение (**Tool Search / Lazy Tool Loading**,
  как Anthropic Tool Search Tool).
- **Два слоя, а не выбор одного:**
  1. **system-driven** (жёсткий): `tools.disabled` — жёсткий бан, эти тулы
     вообще не регистрируются в ToolRegistry, модель не может их включить.
  2. **model-driven**: `tools.default_enabled` — стартовый набор; остальные
     спят, модель «будит» через `manage_tools(action="enable", tools=[...])`.
- Субагент (DelegateTaskTool) — **не мутить**: он уже изолирован (свой
  `LlmEngineFactory::Create` → свой ToolRegistry, без родительского
  `m_registry`). Фидбек 2026-12-10 подтвердил.

### Этап 1 — Min-рычаг (проверка гипотезы «меняем m_localTools»)
Показать, что уже работает: если в Init()/воркере до `LlmEngineFactory::Create`
переписать `m_localTools`, подагент автоматически получит подмножество.
- Тест: временно убрать из `m_localTools` один тул и проверить, что он перестал
  появляться в промпте/вызывается.
- Вывод: подтверждает ли это подход для фичи. (Логично, что да — но проверить.)

### Этап 2 — Ключевая проблема: схема на каждом forward (ПРАВИМ)
`m_specs` **собирается ОДИН РАЗ в конструкторе** (`ToolRegistry.cpp:27-41`), а
`BuildSpecs()` просто `return m_specs;` (`ToolRegistry.cpp:44`). Фильтр в
`BuildSpecs` не сработает — к тому моменту `m_enabledTools` пуст.
**Решение**: вынести сборку `m_specs` в приватный `RebuildSpecs()` и вызывать его
в конструкторе + при каждом изменении включённости.
- `RebuildSpecs()`: очистить `m_specs`, собрать список имён спящих тулов
  (`!IsToolEnabled(name)`), при обходе `m_localTools` и MCP-тулов пропускать
  спящих. Если схема для `manage_tools` и список спящих не пуст — дописать в
  `description` строку «Сейчас выключены (можно включить через enable): ...».
- `BuildSpecs()` остаётся простым: `return m_specs;`.

### Этап 3 — ToolRegistry: включаемость тулов
- `std::unordered_set<std::string> m_enabledTools;` + `bool m_filterEnabled = false;`
  + `m_defaultEnabled;` + приватный `RebuildSpecs();`
- `RegisterTool(std::shared_ptr<Systems::ITool>)` — добавляет в `m_localTools` и
  вызывает `RebuildSpecs()`.
- `SetDefaultEnabled(names)`, `ResetToDefault()`, `EnableTools`, `DisableTools`,
  `ListToolsSummary`, `IsToolEnabled` — все мутящие вызывают `RebuildSpecs()`.
- `manage_tools` (новый лёгкий тул, ~30 строк): `action` ("list"|"enable"|"disable"),
  `tools` (массив имён). Всегда включён (иначе модель заперёт себя).
- **Namespace**: `ITool` живёт в `namespace SHam::Systems` (`ITool.h:7`) — в коде
  писать `Systems::ITool`, а не `Tools::ITool`.

### Этап 4 — Policy: где и что
- Единый источник прав. Форма: `default_enabled` (включены изначально) + `disabled`
  (жёсткий бан).
- `Init()` (`AgentSystem.cpp:59-86`): загрузить policy из конфига
  (`tools.default_enabled`, `tools.disabled`).
- В воркере рекурсии: подать подагенту уже-фильтрованное `m_localTools` (учёт
  policy), а не полную копию.

### Этап 5 — Permission-gating (опасные тулы = system-driven)
- `tools.disabled` в config.json → жёсткий бан (тулы не регистрируются, модель
  их не разбудит через `manage_tools`).
- Разметить опасные тулы (RunCommand, DeleteFile, ...) — жёсткий запрет.
- Сброс обратно в `default_enabled` — автоматически при смене/создании чата
  (`AgentSystem::HandleTask`, если `ev.chatId != m_lastChatId`).

### Этап 6 — KV-кэш llama.cpp (важно!)
- Смена набора тулов между forward = recompute prefix (0.3–0.5с на 4–8к токенов,
  5–10с на 30–50к). В agent-лупе (LoopDetector) это неизбежно.
- Вывод: переключение — **на сессию/чат**, а не на итерацию. `disable` обратно
  невыгодно.

### Этап 7 — Токены и оверхед
- Основной выигрыш — меньше схем в промпте (экономия на каждом forward).
- Не вешать перепроверку policy на каждом forward.

### Этап 8 — Тесты и валидация
- Тул включился → появляется в промпте и вызывается.
- Тул выключен → не появляется в промпте и не вызывается.
- `RebuildSpecs` пере-собирает `m_specs` при `SetDefaultEnabled/EnableTools/
  DisableTools/ResetToDefault/RegisterTool` (иначе фильтрация не применится).
- `tools.disabled` → тул не регистрируется, `manage_tools(enable=...)` не разбудит.
- `manage_tools(list)` показывает `[ВКЛ]/[ВЫКЛ]` + строку «Сейчас выключены».
- `ResetToDefault()` при смене чата.
- Конфиг переключает включённость.

### Этап 9 — Docs / конфиг
- Добавить `tools.default_enabled`, `tools.disabled` в config.json.
- Обновить README (если меняем дефолты и поля конфига).

---

## Заметки/решения

- **Определение фичи** — в заметке id=12 (todo).
- **Факт-карта кода** — в заметке id=13 (architecture).
- **Рабочий паттерн** — DelegateTaskTool (`src/Tools/DelegateTaskTool.{h,cpp}`):
  поднабор инструментов + отдельный `LlmEngineFactory::Create`.
- **Ограничение MSVC 14.44** — коллекция тулов должна быть членом класса
  (shared_ptr), не локальным `vector<unique_ptr>`.
- **Лимит** — `maxToolIterations` реально применяется в цикле вызовов
  инструментов (`LlmEngine.cpp:70`).
