# ТЗ: Динамические инструменты (permission-gating / Tool Search)

Реализовать управляемое включение/выключение набора инструментов. NOT «режим под настроением модели» — это **Tool Search / Lazy Tool Loading** (как у Anthropic), два независимых слоя.

---

## 0. Решение (уже принято, не менять)

- **system-driven (жёсткий бан):** `tools.disabled` в config.json → такие тулы вообще НЕ регистрируются в ToolRegistry. Модель их не видит и включить через `manage_tools` не может.
- **model-driven (ленивое включение):** `tools.default_enabled` — стартовый набор. Остальные «спят» в `m_localTools`, но с флагом `disabled`. Модель «будит» через `manage_tools(action="enable", tools=[...])`, что пересобирает схемы (`RebuildSpecs`) и пересоздаёт движок.
- **Субагент (DelegateTaskTool) НЕ МУТИТЬ** — он уже изолирован (свой `LlmEngineFactory::Create` → свой `ToolRegistry`, без родительского `m_registry`).

---

## 1. Критический архитектурный барьер

Схемы инструментов собираются **ОДИН РАЗ в конструкторе** и НЕ обновляются:

- `ToolRegistry` конструктор (`src/Llm/ToolRegistry.cpp:27-42`): сразу складывает все `m_specs`.
- `ToolRegistry::BuildSpecs()` (`ToolRegistry.cpp:44`) → просто `return m_specs;`.
- `LlmEngine` конструктор (`LlmEngine.cpp:17`) → `m_registry(std::move(tools), ...)` — конструктор вызывается один раз.
- `BuildRequest()` (`LlmEngine.cpp:302`): `request.tools = m_registry.BuildSpecs()` — **все схемы на каждом forward**. Это то, что растёт с набором тулов и «захламляет» контекст.

Фильтр в `BuildSpecs` НЕ сработает: к моменту его вызова `m_specs` уже собран целиком.

**Решение:** вынести сборку `m_specs` в приватный `RebuildSpecs()` и вызывать его:
- в конструкторе `ToolRegistry` (как сейчас);
- при любом изменении включённости (`SetDefaultEnabled`, `EnableTools`, `DisableTools`, `ResetToDefault`, `RegisterTool`).

`BuildSpecs()` остаётся `return m_specs;` (конст, без изменений).

---

## 2. Policy-конфиг

Добавить в config.json раздел `tools`:

```json
"tools": {
  "default_enabled": ["read_file", "edit_file", "list_dir", "write_file", "grep", "read_file", "list_dir"],
  "disabled": ["run_command"]
}
```

- `default_enabled` — включены по умолчанию (остальное спит).
- `disabled` — жёсткий бан (эти тулы вообще не регистрируются).
- Чтение: `ctx.config.Get<std::vector<std::string>>("tools.default_enabled", <все>)`, `ctx.config.Get<std::vector<std::string>>("tools.disabled", {})`.
  - ⚠️ `Config::Get<T>` с `T = std::vector<std::string>` может не поддерживаться — проверить `Config.cpp`. Если не поддерживается, парсить вручную через `Raw().at("tools")` (как делается для MCP servers).

---

## 3. Хранение включённости в ToolRegistry

В `ToolRegistry.h` добавить:

```cpp
#include <unordered_set>
#include <vector>

private:
    std::vector<std::shared_ptr<Systems::ITool>> m_localTools;
    std::vector<std::unique_ptr<Systems::McpClient>> m_mcp;
    std::vector<ToolSpec> m_specs;
    std::unordered_set<std::string> m_enabledTools;      // имена включённых
    std::unordered_set<std::string> m_disabledTools;     // имена жёстко-забаненных (system-driven)
    bool m_rebuildOnRegister = true;                     // для RegisterTool
    bool m_rebuildOnMutate = false;                      // для Enable/Disable/Reset
    std::vector<std::string> m_wakingTools;              // имена, которые «просыпаются» (для описания)
```

`m_disabledTools` — жёсткий бан: такие тулы при `RegisterTool` просто НЕ добавляются в `m_localTools`.

---

## 4. ToolRegistry API

### Header (`ToolRegistry.h`)

Добавить методы:

```cpp
// Установить жёсткий бан (system-driven): эти тулы вообще не регистрируются.
void SetDisabled(const std::vector<std::string>& names);

// Установить стартовый набор (model-driven).
void SetDefaultEnabled(const std::vector<std::string>& names);

// Будить спящих тулов по имени. Возвращает список пробуждённых.
std::vector<std::string> EnableTools(const std::vector<std::string>& names);

// Усыпить тулы. Возвращает список усыпленных.
std::vector<std::string> DisableTools(const std::vector<std::string>& names);

// Сброс к дефолту (при смене чата / для safety).
void ResetToDefault();

// Список доступных (зарегистрированных) имён.
std::vector<std::string> ListToolNames() const;

// Есть ли среди включённых.
bool IsToolEnabled(const std::string& name) const;

// Есть ли среди спящих (зарегистрирован, но выключен).
bool IsToolSleeping(const std::string& name) const;
```

### RebuildSpecs (логика, `ToolRegistry.cpp`)

```cpp
void ToolRegistry::RebuildSpecs()
{
    m_specs.clear();
    const std::string nsSep = kNamespaceSep;

    // Локальные — только включённые.
    for (const auto& t : m_localTools) {
        const std::string name = t->getName();
        if (m_disabledTools.count(name)) continue;   // жёсткий бан
        if (!m_enabledTools.count(name)) continue;   // спит
        m_specs.push_back({t->getName(), t->getDescription(), t->getParameters()});
    }

    // MCP — всегда включены (динамические тулы — про локальные тулы).
    for (const auto& client : m_mcp) {
        if (!client) continue;
        const std::string serverId = client->GetServerId();
        for (const auto& t : client->GetTools()) {
            std::string prefixedName = serverId + nsSep + t.name;
            m_specs.push_back({prefixedName, t.description, t.input_schema});
        }
    }

    // Если пробудились тулы — запомним их имена для описания в схеме.
    m_wakingTools.clear();
    for (const auto& name : m_enabledTools)
        if (m_wakingTools.empty() || !m_wakingTools.empty() && name != m_wakingTools.front())
            m_wakingTools.push_back(name); // упрощение: храним как есть
}
```

### BuildSpecs — дописка для manage_tools

`BuildSpecs()` остаётся конст, но перед возвратом добавляем подсказку модели:

```cpp
std::vector<ToolSpec> ToolRegistry::BuildSpecs() const
{
    std::vector<ToolSpec> specs = m_specs;

    // Если есть спящие тулы — добавляем в description каждого включённого тула
    // строку-подсказку, что можно включить. Это даёт модели рычаг «проснуться».
    if (!m_enabledTools.empty() && /*есть спящие*/) {
        std::vector<std::string> sleeping;
        for (const auto& t : m_localTools) {
            const std::string name = t->getName();
            if (m_disabledTools.count(name)) continue;
            if (!m_enabledTools.count(name)) sleeping.push_back(name);
        }
        if (!sleeping.empty()) {
            std::string hint = " (note: additional tools are available but disabled; you can enable them via the manage_tools tool)\n";
            for (auto& s : specs) s.description += hint;
        }
    }
    return specs;
}
```

> ⚠️ `BuildSpecs` const, а `EnableTools` мутирует — поэтому после `EnableTools` **обязательно** `RebuildSpecs()` (который вызывается из мутящих методов), иначе новый набор не попадёт в `m_specs`.

---

## 5. manage_tools — новый инструмент

Лёгкий тул (~40 строк). **Всегда включён** (иначе модель заперёт себя).

### Параметры (getParameters)

```json
{
  "type": "object",
  "properties": {
    "action": {"type": "string", "enum": ["list", "enable", "disable"], "description": "list — список доступных тулов со статусом; enable — включить спящих; disable — усечь"},
    "tools": {"type": "array", "items": {"type": "string"}, "description": "enable/disable: имена тулов. list — опционально"}
  },
  "required": ["action"]
}
```

### Поведение

- `action="list"` (без `tools`): вернуть JSON `{"available": [["read_file", "ВКЛ"], ["run_command", "ВЫКЛ"]], "disabled": ["run_command"]}`.
- `action="enable", tools=[...]`: для каждого имени — если спит → `EnableTools` → `RebuildSpecs` → `RebuildEngine` (пересоздать движок с новым набором). Если жёстко забанен → ошибка «tool is banned». Если уже включён → «already enabled».
- `action="disable", tools=[...]`: `DisableTools` → `RebuildSpecs` → `RebuildEngine`.

### Критичный момент: пересоздание движка

Поскольку `m_specs` собирается в конструкторе `ToolRegistry`, а `LlmEngine` держит `m_registry` и `m_executor` — после изменения набора тулов нужно пересобрать движок:

```cpp
std::unique_ptr<LlmEngine> newEngine = LlmEngineFactory::Create(m_llmConfig, m_localTools, m_mcpClients, m_stopSource.get_token());
// перенести handlers, store, коллбэки
```

> ⚠️ Это самое сложное. `LlmEngine` создаётся в `AgentSystem::Init` через `LlmEngineFactory::Create`. Нужно вынести пересоздание в общий метод (в `AgentSystem` или `ToolRegistry`), чтобы не дублировать логику.

**KV-cache warning (Этап 6):** смена набора тулов = recompute prefix (0.3–0.5с на 4–8к, 5–10с на 30–50к). Поэтому:
- переключение — на сессию/чат, а не на итерацию;
- `disable` обратно невыгодно (не делать мгновенного реверса).

---

## 6. Интеграция в AgentSystem

### 6.1 Init — загрузка policy

```cpp
// Читаем policy
const auto& toolsNode = ctx.config.Raw().value("tools", nlohmann::json::object());
std::vector<std::string> disabled = ctx.config.Get<std::vector<std::string>>("tools.disabled", {});
std::vector<std::string> defaultEnabled = ctx.config.Get<std::vector<std::string>>("tools.default_enabled", <все});
```

### 6.2 Перед созданием движка — настроить ToolRegistry

Поскольку `LlmEngine` создаёт `m_registry` внутри себя, нужно либо:
- **Вариант А (рекомендуется):** добавить в `EngineConfig` поля `tools.disabled` / `tools.default_enabled`, и в `LlmEngine` конструкторе передать их в `ToolRegistry`. Тогда policy применяется сразу при создании.
- **Вариант Б:** пересоздавать движок при `manage_tools`.

Реализуем **Вариант А**: policy зашит в `EngineConfig`, применяется один раз в конструкторе.

### 6.3 EngineConfig

```cpp
struct EngineConfig {
    ...
    std::vector<std::string> toolsDisabled;      // system-driven бан
    std::vector<std::string> toolsDefaultEnabled; // model-driven старт
};
```

### 6.4 ResetToDefault при смене чата

В `AgentSystem::HandleTask`:

```cpp
if (ev.chatId != m_lastChatId) {
    // Новый чат — сбрасываем включённость к дефолту (permission-gating сбрасывается).
    if (m_llmClient) {
        // извлечь policy из конфига и применить ResetToDefault
    }
    m_lastChatId = ev.chatId;
}
```

> ⚠️ Для этого нужен доступ к `ToolRegistry` из `AgentSystem` или через публичные методы `LlmEngine` (`LlmEngine::ResetToDefault()`).

---

## 7. Permission-gating (Этап 5)

- `tools.disabled` → жёсткий бан (тулы не регистрируются).
- Разметить опасные тулы (RunCommand, DeleteFile, ...) как жёстко-забаненные по умолчанию в конфиге.
- Сброс к `default_enabled` — при смене/создании чата (см. 6.4).

---

## 8. Тесты и валидация (Этап 8)

1. **Тул включился** → появляется в промпте (`request.tools`) и вызывается (`ToolExecutor::Resolve`).
2. **Тул выключен** → НЕ появляется в промпте и НЕ вызывается.
3. **RebuildSpecs** пере-собирает `m_specs` при `SetDefaultEnabled/EnableTools/DisableTools/ResetToDefault/RegisterTool`.
4. **`tools.disabled`** → тул не регистрируется, `manage_tools(enable=...)` не разбудит (возвращает ошибку «banned»).
5. **`manage_tools(list)`** → показывает статус `[ВКЛ]/[ВЫКЛ]` + подсказку в схеме.
6. **`ResetToDefault()`** при смене чата.
7. **Конфиг** переключает включённость.

> ⚠️ Тесты — без LLM. Проверяем: `ToolRegistry.BuildSpecs()` содержит/не содержит тул, `manage_tools` меняет состояние, `RebuildSpecs` вызывается. Unit-тесты на `ToolRegistry` и `ManageToolsTool`.

---

## 9. Docs / конфиг (Этап 9)

- Добавить `tools.default_enabled`, `tools.disabled` в config.json + в ApplyDefaults.
- Обновить README (если меняем дефолты и поля конфига).

---

## 10. Файлы для изменения

| Файл | Что менять |
|------|-----------|
| `src/Llm/ToolRegistry.h` | поля `m_enabledTools`, `m_disabledTools`, `m_wakingTools`, `m_rebuildOnMutate`; API-методы |
| `src/Llm/ToolRegistry.cpp` | `RebuildSpecs()`, `BuildSpecs()` (подсказка), новые методы |
| `src/Llm/LlmEngine.h` | поля `toolsDisabled`, `toolsDefaultEnabled` в `EngineConfig`; `ResetToDefault()` |
| `src/Llm/LlmEngine.cpp` | конструктор применяет policy к `m_registry` |
| `src/Llm/LlmEngineFactory.h/.cpp` | (возможно) — если нужен отдельный конструктор для пересоздания |
| `src/Systems/AgentSystem.h/.cpp` | загрузка policy в Init; пересоздание движка при `manage_tools`; ResetToDefault при смене чата |
| `src/Tools/ManageToolsTool.{h,cpp}` | новый инструмент |
| `config.json` | раздел `tools` |
| `src/Core/Config.cpp` | дефолты `tools.*` |
| `README.md` | документация по `tools.*` |

---

## 11. Порядок реализации

1. ToolRegistry: поля + `RebuildSpecs()` + мутящие методы.
2. `manage_tools` тул.
3. EngineConfig: `toolsDisabled` / `toolsDefaultEnabled`.
4. AgentSystem Init: загрузка policy → в EngineConfig → в ToolRegistry.
5. Пересоздание движка при `manage_tools` (вынести в метод).
6. ResetToDefault при смене чата.
7. Unit-тесты ToolRegistry + ManageToolsTool.
8. Конфиг + README.
