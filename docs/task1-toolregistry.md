# ЗАДАЧА 1/3 — Динамическая фильтрация и пересборка схем в ToolRegistry

> Это полная, самодостаточная задача. Передай её агенту (или мне в новом чате)
> целиком. В ней уже зашиты все архитектурные факты, которые я установил при
> разведке — агенту НЕ нужно заново читать всё, он должен действовать по
> инструкциям, но имеет право сверяться с файлами.

---

## 0. КОНТЕКСТ (почему это нужно)

Проект Smart Hammer (SHam) — C++ ИИ-агент на llama.cpp. У него есть набор
инструментов (тулов), доступ к которым контролируется через `m_localTools`
(в `AgentSystem.h:63`). На каждом `forward` в промпт уходит схема **всех**
тулов — это «захламляет» контекст и жрёт токены.

Реализуем **Tool Search / Lazy Tool Loading** (как у Anthropic): тулы можно
временно «усыплять» — они остаются зарегистрированы, но в промпт не уходят.
Это даёт экономию токенов + permission-gating (опасные тулы можно жёстко
запретить) + повторяет DelegateTaskTool.

**Два слоя:**
1. **system-driven** (жёсткий): `tools.disabled` в config.json — жёсткий бан,
   эти тулы вообще не регистрируются в ToolRegistry, модель их не может
   включить даже через `manage_tools`.
2. **model-driven**: `tools.default_enabled` — стартовый набор; остальные
   спят, модель «будит» через `manage_tools(action="enable", tools=[...])`.

**ВАЖНО:** Субагент (DelegateTaskTool) — **НЕ МУТИТЬ**. Он уже полностью
изолирован (свой `LlmEngineFactory::Create` → свой `ToolRegistry`, без
родительского `m_registry`).

Запрещено: `git checkout`, `git reset`, коммитить. Все изменения — локально.

---

## 1. ФАКТ-КАРТА (что уже есть в коде)

Прочитай и сверься с этим перед правкой:
- `src/Llm/ToolRegistry.h`, `src/Llm/ToolRegistry.cpp` — **основная цель**.
- `src/Llm/LlmTypes.h` (строки ~27-31) — структура `ToolSpec = {name, description, parameters}`.
- `src/Tools/ITool.h` (строки ~7-25) — интерфейс `ITool` (namespace `SHam::Systems`),
  4 pure virtual: `getName`, `getDescription`, `getParameters`, `execute`.
- `src/Llm/LlmEngine.h`, `src/Llm/LlmEngine.cpp` (~280-320) — `m_registry`,
  `ToolSpecs()`, `BuildSpecs()` вызывается в `BuildRequest`.
- `src/Tools/McpClient.h` — MCP-тулы (`namespace SHam::Systems`),
  `m_mcp = vector<unique_ptr<McpClient>>`, имена тулов `<serverId>__<toolName>`.

**КРИТИЧЕСКИЙ факт (самый важный, не пропусти):**
- `m_specs` в `ToolRegistry` **СОБИРАЕТСЯ ОДИН РАЗ в конструкторе**
  (`ToolRegistry.cpp:27-41`):
  ```cpp
  ToolRegistry::ToolRegistry(localTools, mcpClients)
      : m_localTools(std::move(localTools)), m_mcp(std::move(m_mcp)) {
      for (const auto& t : m_localTools)
          m_specs.push_back({t->getName(), t->getDescription(), t->getParameters()});
      // ... MCP
  }
  ```
- `BuildSpecs()` — это просто `return m_specs;` (`ToolRegistry.cpp:44`).

**Последствие:** если поставить фильтр в `BuildSpecs()`, он НЕ сработает —
`m_specs` уже собрано в конструкторе, а `m_enabledTools` к тому моменту пуст
(ничего не включили). Фильтр будет смотреть на пустой `m_enabledTools` → все
тулы покажутся «включёнными» → фильтрация не применится.

**Решение:** вынести сборку `m_specs` из конструктора в приватный метод
`RebuildSpecs()`, вызывать его в конструкторе + при каждом изменении
включённости.

---

## 2. КОНКРЕТНЫЕ ПРАВИЛА РЕАЛИЗАЦИИ

### 2.1. Файл `src/Llm/ToolRegistry.h`

1. Добавь `#include <unordered_set>`.

2. В секции `public:` добавь методы:
   ```cpp
   void RegisterTool(std::shared_ptr<Systems::ITool> tool);
   void SetDefaultEnabled(const std::vector<std::string>& names);
   void ResetToDefault();
   std::vector<std::string> EnableTools(const std::vector<std::string>& names);
   std::vector<std::string> DisableTools(const std::vector<std::string>& names);
   std::string ListToolsSummary() const;
   bool IsToolEnabled(const std::string& name) const;
   ```

3. В секции `private:` добавь:
   ```cpp
   void RebuildSpecs();
   bool m_filterEnabled = false;
   std::unordered_set<std::string> m_defaultEnabled;
   std::unordered_set<std::string> m_enabledTools;
   ```

### 2.2. Семантика методов (точно)

- **`IsToolEnabled(name)` (const):**
  Возвращает `true`, если:
  - `!m_filterEnabled` (режим «всё включено» — по умолчанию), ИЛИ
  - `name == "manage_tools"` (этот тул всегда доступен, иначе модель заперёт себя), ИЛИ
  - `m_enabledTools.count(name) > 0`.

- **`SetDefaultEnabled(names)`** (names — `default_enabled` из конфига):
  - Если `names` **не пуст** → `m_filterEnabled = true`, сохраняем `names` в
    `m_defaultEnabled` и `m_enabledTools`, затем `RebuildSpecs()`.
  - Если `names` **пуст** → `m_filterEnabled = false`, затем `RebuildSpecs()`.

- **`ResetToDefault()`** (вызывается при смене чата):
  - Если `m_filterEnabled == true` → `m_enabledTools = m_defaultEnabled`,
    затем `RebuildSpecs()`.
  - Если `m_filterEnabled == false` → ничего не меняет (всё и так включено),
    просто `RebuildSpecs()` для единообразия.

- **`EnableTools(names)`** → возвращает список **реально** включённых:
  - Для каждого имени из `names`: если такой тул реально зарегистрирован
    (есть в `m_localTools` ИЛИ в MCP-тулах `m_mcp`) — добавляем в
    `m_enabledTools`, запоминаем результат.
  - Вызываем `RebuildSpecs()`.
  - Возвращаем список реально включённых (отфильтрованный).

- **`DisableTools(names)`** → возвращает список **реально** отключённых:
  - Для каждого имени из `names`: удаляем из `m_enabledTools`, ЕСЛИ это не
    `"manage_tools"` (этот тул нельзя выключить — иначе модель заперёт себя).
  - Вызываем `RebuildSpecs()`.
  - Возвращаем список реально отключённых (отфильтрованный).

- **`RegisterTool(tool)`**:
  - Добавляет `tool` в `m_localTools`, затем `RebuildSpecs()`.

- **`ListToolsSummary()` (const):**
  - Возвращает читаемый строку со списком **всех** зарегистрированных тулов
    (из `m_localTools` + MCP-тулов).
  - Для каждого: `[ВКЛ]` если `IsToolEnabled(name)`, иначе `[ВЫКЛ]`, + первая
    строка `getDescription()`.
  - Пример формата: `"[ВКЛ] read_file\n[ВЫКЛ] run_command — Execute shell command"`.

### 2.3. Файл `src/Llm/ToolRegistry.cpp`

1. **Вынеси логику заполнения `m_specs` из конструктора в `RebuildSpecs()`.**
   В конструкторе оставь только один вызов: `RebuildSpecs();`.

2. **`RebuildSpecs()` должен:**
   - Очистить `m_specs` (`m_specs.clear()`).
   - Собрать список имён **всех** зарегистрированных тулов (из `m_localTools`
     + MCP-тулов), для которых `!IsToolEnabled(name)` — это «спящие» тулы.
   - При обходе по `m_localTools` и MCP-тулам: **пропускать** те, для которых
     `!IsToolEnabled(name)` (их схемы в промпт не уйдут).
   - **Особый случай `manage_tools`:** если для `manage_tools` собирается схема
     И `m_filterEnabled == true` И список спящих тулов **не пуст** — допиши в
     конец её `spec.description` компактную строку:
     ```
     "\nСейчас выключены (можно включить через enable): " + <список имён
     спящих через запятую с пробелом>
     ```
     (это чтобы модель всегда видела, какие тулы можно разбудить, без лишнего
     вызова list).
   - `m_specs` должен содержать схемы **только включённых** тулов (плюс доп.
     описание для `manage_tools`).

3. **`BuildSpecs()` оставь простым:** `return m_specs;`

4. Вызови `RebuildSpecs()` в конструкторе и в телах: `RegisterTool`,
   `SetDefaultEnabled`, `EnableTools`, `DisableTools`, `ResetToDefault`.

---

## 3. ПОСЛЕ СБОРКИ

1. Скомпилируй проект (`cmake --build build` или как в проекте настроено).
2. Отчитайся по результатам: что добавлено, какие ошибки были и как решены.
3. Проверь, что `RebuildSpecs()` действительно пересобирает `m_specs` (мысль:
   можно сделать debug-проверку — включить/выключить тул и убедиться, что
   `BuildSpecs()` изменился).

---

## 4. ЧЕКЛИСТ «сделано»

- [ ] `#include <unordered_set>` добавлен.
- [ ] 7 публичных методов объявлены.
- [ ] 4 приватных поля/метода объявлены (`RebuildSpecs`, `m_filterEnabled`,
     `m_defaultEnabled`, `m_enabledTools`).
- [ ] `RebuildSpecs()` вынесен из конструктора, вызывается в нём.
- [ ] `IsToolEnabled` учитывает все 3 условия (`!m_filterEnabled` / `manage_tools` /
     `m_enabledTools.count`).
- [ ] `EnableTools` фильтрует по реально существующим тулам + не ломает `manage_tools`.
- [ ] `DisableTools` не выключает `manage_tools`.
- [ ] `ListToolsSummary` показывает `[ВКЛ]/[ВЫКЛ]`.
- [ ] `BuildSpecs()` пропускает спящих, но дописывает список выключенных для
     `manage_tools`.
- [ ] `RebuildSpecs` вызывается во всех 5 мутящих местах.
- [ ] Проект скомпилировался без ошибок.

---

## 5. СТЫК С ЗАДАЧЕЙ 2/3

После выполнения этой задачи:
- `LlmEngine` получит обёртки `Registry()` / `Registry() const` →
  `Registry().SetDefaultEnabled(...)`, `Registry().EnableTools(...)`,
  `Registry().DisableTools()`, `Registry().ListToolsSummary()`.
- `ManageToolsTool` (Задача 2) будет вызывать `m_registry->ListToolsSummary()`,
  `m_registry->EnableTools(...)`, `m_registry->DisableTools(...)` — этот код
  должен компилироваться «из коробки».
- Namespace: `ITool` живёт в `namespace SHam::Systems` — в коде писать
  `Systems::ITool`, а не `Tools::ITool`.
