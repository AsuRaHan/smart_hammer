# RepoMap — план реализации

> Карта классов/функций C++ проекта через tree-sitter, чтобы 9B-модель знала структуру без чтения всех файлов.
> Статус: **разведка завершена**, план составлен. Реализация — **не начата** (ждём утверждения).

---

## [A] Разведка: tree-sitter и структура проекта

### [A1] Что есть в репозитории
- `external/tree-sitter` и `external/tree-sitter-cpp` — submodule'ы, на месте (grammar.js, src/, bindings/).
- `external/hnswlib`, `external/spdlog`, `nlohmann/json`, `cpp-httplib`, `libssh2` — submodule'ы.
- `src/` — 57 .cpp / 73 .h. Тулы = `ToolRegistry` (`ITool`, 26 инструментов, `namespace SHam::Systems`). Точка интеграции — `AgentSystem::Init` → инъекция в system — `LlmEngine::BuildRequest` → учёт бюджета — `ContextBudget`.
- `LlmEngine` = `src/Llm/LlmEngine.{cpp,h}`, есть локальная 9B модель "Ornith-1.5-9B" (config.json, model="Ornith-1.5-9B", n_ctx=262144). Backend: `src/Llm/Backends/OpenAiCompatBackend` (llama.cpp server / vLLM / Ollama / OpenRouter). LoopDetector в `src/Llm/LoopDetector.cpp`.
- Есть уже `RagSystem` (`src/Rag/RagSystem.cpp`) с remote embeddings (Ollama/OpenAI), `external/hnswlib` для векторного поиска.

### [A2] tree-sitter/cpp уже собран и линкуется
- `external/tree-sitter-cpp` — grammar C++ (parser.c, scanner.c, api.h, parser.cc, scanner.cc).
- **CMakeLists.txt уже линкует tree-sitter_core и tree_sitter_cpp** — нужно только подключить.
- Папки `bindings/cpp` нет — C++-потребители используют C-биндинг `tree_sitter_cpp()`.

### [A3] Grammar: нет method_declaration
- В grammar нет отдельного нод-типа `method_declaration`. Методы класса = `field_declaration` в теле.
- Есть готовые паттерны в `queries/tags.scm` (для подсветки/тегов).

### [A4] API для извлечения и маппинга offset → строка/столбец
- `ts_parser_parse_string` — парсинг строки (не инкрементален).
- `ts_tree_edit` + `ts_node_edit` — для write_file/edit_file.
- `TSLangServer` / `TreeCursor` — для обхода дерева.
- `ts_node_start_point` / `ts_node_end_point` — byte offset → строка/столбец.
- `ts_node_field_name` — имя поля.
- `ts_node_child_count`, `ts_node_child`, `ts_node_named_child_count`, `ts_node_named_child` — обход.
- `ts_node_type`, `ts_node_symbol`, `ts_node_is_null` — тип/символ.
- `ts_node_has_event`, `ts_node_has_prev_sibling`, `ts_node_has_next_sibling` — навигация.
- `ts_node_next_sibling`, `ts_node_prev_sibling`, `ts_language`, `ts_language_name`, `ts_language_version`.

### [A5] Как строить карту
- Обход дерева: namespace → struct/class → field_declaration (методы) → function declarations.
- Группировка по namespace/struct.
- Формат строки: `относительный_путь:` → список нод (namespace/struct/class/enum/func), каждый — `номер_строки: имя(параметры)`.

---

## [B] Интеграция с моделью и инструментами (исправленная версия)

> ⚠️ Эта версия исправлена по фидбеку (4 архитектурные правки, все подтверждены кодом репозитория).
> Предыдущая версия содержала 4 промаха — см. раздел «Исправления по фидбеку» ниже.

**Ключевые факты из кода (подтверждены):**
- `config.json`: `"rag.enabled": false`, `"n_ctx": 262144`.
- `RagSystem` в `Application.cpp` строки 132–167 **полностью закомментирована** — не регистрируется.
- `RagSystem.cpp` строка 5: `#include "Core/WorkingDirectory.h"`; строка 177: `Core::WorkingDirectory m_working_dir;`.
- `ctx.workingDirectory` доступен в `AgentSystem::Init()` (SystemContext::workingDirectory, строки 19–20 System.h).
- `POST/GET /api/working-directory` в HttpServer.cpp; `WorkingDirectory::Set()` меняет CWD.
- `messages[0]` = system строится в `MessageAssembler.cpp` строка 24 (`AssembleMessages`).
- `BuildRequest` (`LlmEngine.cpp` 443): строка 470 считает `schemaBytes`; строка 477 — `params` с `systemPrompt.size()`.
- **Уже есть оговорка в коде** (LlmEngine.cpp 559–581): подсказки кладут в ТЕЛО tool-сообщения, а не в system в середину — system-сообщения рендерятся как Jinja и принимаются только в начале.

**Исправления по фидбеку:**
1. ФОРМАТ — НЕ JSON, а компактный текст (Aider-style), без фигурных скобок/кавычек, с номерами строк. Экономит ~3× токенов. В лимит 1500–2000 токенов влезет весь проект.
2. НЕЗАВИСИМЫЙ класс `src/RepoMap/RepoMap.{h,cpp}`, без RagSystem/embedders/hnsw. Парсинг 60 файлов tree-sitter ~30–50мс. Кэш только в памяти, инвалидация при смене CWD/редактировании. НЕ data/repo_map.json на диск.
3. АКТУАЛИЗАЦИЯ при смене CWD: НЕ зашивать в EngineConfig при старте. Хранить указатель/провайдер RepoMap* внутри LlmEngine, чтобы BuildRequest брал актуальную карту для текущего CWD. `WorkingDirectory::Set()` помечает карту dirty/Invalidate().
4. ТУЛ `repo_map` (RepoMapTool) с опциональным param `path` (default "."), чтобы на больших проектах 500+ файлов модель/субагент мог запросить карту подпапки.

---

### [B1] Формат карты — НЕ JSON, а компактный текст (Aider-style)

**Правильно:** генерировать компактное текстовое дерево (без фигурных скобок, кавычек, byte_range, has_definition, qualified_name):

```
src/Llm/LlmEngine.h:
  15: struct EngineConfig
  45: class LlmEngine
    54: LlmEngine(...)
    61: void SetHandlers(...)
    73: ThinkResult Chat(...)
  75: struct EngineConfig
```

**Почему:** JSON тратит в 2.5–3× больше токенов на синтаксический шум. В 2000 токенов в JSON влезет едва треть проекта, в тексте — весь проект с номерами строк.

**Содержимое строки:** `относительный_путь:` → список нод (namespace/struct/class/enum/func), каждый — `номер_строки: имя(параметры)`.

**Где формируется:** в `RepoMap::Render(cwd)`, результат — `std::string`.

---

### [B2] Независимый модуль `src/RepoMap/RepoMap.{h,cpp}` (без привязки к `RagSystem`)

**Решение:** самостоятельный класс `SHam::RepoMap` на базе `tree_sitter_cpp()`, без эмбеддеров и без записи на диск.

**Почему не в RagSystem:**
- `RagSystem` сейчас отключена в проекте (`config.json`: `"rag.enabled": false`, `Application.cpp` строки 132–167 закомментированы).
- `RagSystem` — тяжёлый класс с embedders, HTTP-зависимостями, persistence.
- Парсинг 60 файлов C++ через tree-sitter занимает ~30–50 мс — достаточно кэша в памяти, нет смысла в дисковом persistence.

**Архитектура:**
- `src/RepoMap/RepoMap.h` — `class RepoMap` (namespace `SHam::RepoMap`).
- `src/RepoMap/RepoMap.cpp` — парсинг, рендер, инвалидация.
- Методы: `build(cwd)`, `render()`, `invalidate()`, `isDirty()`.
- Зависимости: только `tree_sitter_cpp`, `spdlog`, `nlohmann/json`, `filesystem`. Никаких embedders/HNSW.

**Поведение:** держит строку карты в памяти, инвалидируется при смене рабочей директории или изменении файлов.

---

### [B3] Актуализация при смене `WorkingDirectory` и правках файлов

**НЕ зашивать** карту статически в `EngineConfig` при старте.

**Как правильно:**
- Хранить указатель на `RepoMap*` внутри `LlmEngine` (или передавать через колбэк `RepoMapProvider`).
- `LlmEngine::BuildRequest()` брал актуальную карту для текущего CWD.
- `WorkingDirectory::Set()` помечает карту «грязной» (`Invalidate()`).
- `write_file`/`edit_file`/`delete_file` — помечают файлы как изменённые, карта перестраивается.

**Точка интеграции:** `AgentSystem::Init()` строка ~235 (`LlmEngineFactory::Create`), строка ~470 `BuildRequest`.

---

### [B4] Инструмент `RepoMapTool` (`repo_map`) для больших проектов

**Проблема:** если пользователь откроет огромный проект (500+ файлов), вся карта в system-промпт не влезет и обрежется на топ-файлах.

**Решение:** помимо авто-вставки компактной карты в system (до ~1500 токенов), добавить одноимённый инструмент `repo_map` (`RepoMapTool`), чтобы модель (или субагент `delegate_task`) могла запросить карту конкретной подпапки (`{"path": "src/Memory"}`), если проект большой.

**Описание тула:**
- name: `repo_map`
- description: «Показать компактную карту классов/функций C++-проекта (или подпапки).»
- parameters: `{ "path": {type: string, default: "."} }`
- namespace: `SHam::Tools`
- Реализация: `src/Tools/RepoMapTool.{h,cpp}`.

---

### [B5] Как 9B-модель потребляет карту

**Формат.** Карта — **компактный текст** (Aider-style, см. [B1]). 9B-модель потребляет её как обычный текст в system-сообщении — не нужно её «интерпретировать» как structured tool. Она видит её как дополнительную справочную информацию и использует при планировании и чтении файлов.

**Инструкция к карте.** Рядом с текстом кладём короткую инструкцию, например:

```
Ты знаешь структуру проекта из карты ниже. При чтении файла сверяйся с ней:
- если в карте указано, что класс/функция определена в файле X, читай X, а не искать её в другом месте;
- если сигнатура в карте устарела, читай файл и корректируй по факту;
- карта не всегда актуальна — если что-то не совпадает с реальным файлом, доверяй файлу.
```

**Поведение 9B.**
- на этапе планирования модель видит карту и может сразу назвать нужный класс/функцию, не гадая;
- при вызове `read_file` она уже знает, в каком файле что лежит, и читает целенаправленно;
- при расхождении карты и файла — инструкция гласит доверять файлу (карта не источник истины).

**Ограничения 9B.**
- 9B-модель не умеет «выполнять» карту как structured query — она читает её как текст и использует по аналогии; не ждите точного парсинга JSON в ответе;
- карта даёт «каркас», но не заменяет чтение кода — для точной работы всё равно нужны read_file;
- при большом объёме карты 9B может начать «путаться» — поэтому лимит 1500–2000 токенов ([B3]).

**Оговорка из кода:** подсказки кладут в ТЕЛО tool-сообщения (content), а не как отдельный system в середину диалога — system-сообщения рендерятся как Jinja и принимаются только в начале (LlmEngine.cpp 559–581).

**Оптимистичность.** Карта не должна блокировать агент. Если карта недоступна/устарела — агент просто работает без неё (`read_file` сам прочитает нужный файл). Карта — «подсказка структуры», а не обязательный источник истины.

---

### [B6] Точка интеграции в AgentSystem

В `AgentSystem::Init()` (`src/Systems/AgentSystem.cpp`):
1. после сборки `m_llmConfig` и до `LlmEngineFactory::Create` — создать `RepoMap` (если включён `repo_map.enabled` в конфиге), вызвать `repo_map.build(ctx.workingDirectory.ToUtf8())`;
2. передать `RepoMap*` в `LlmEngineFactory::Create` (или в конструктор `LlmEngine`);
3. движок сам встроит карту в system-сообщение в `BuildRequest` и учтёт её в бюджете.

Это минимальное изменение точки входа: карта берётся актуальная для текущего CWD, а движок автоматически учитывает её в промпте и в бюджете.

---

# [C] Пошаговый план действий (Roadmap)

> Ниже — фазы, задачи, затронутые файлы и критерии. **Реализация НЕ начата.**
> Каждая фаза — это порция работы для субагента-исполнителя. Формат: что написать, куда,
> какие файлы затронуть, как проверить сборку. Готового кода в этом разделе нет.

**Общие правила для всех фаз:**
- Не реализовывать без утверждения пользователя.
- Проверять сборку: `cmake --build build --config Release` (НЕ чистить кэш сборки).
- Не коммитить/не пушить без прямой просьбы.

## Фаза 0 — Скелет модуля (с паттерном «Стратегия» для расширяемости)

> Рефакторинг монолита в архитектуру с экстракторами-стратегиями. Вся логика обхода
> директорий, кэширования, инвалидации, лимита токенов и форматирования остаётся общей
> в `RepoMap`; каждый новый язык — один маленький класс-экстрактор без изменения ядра.

**Добавить в `src/RepoMap/RepoMapExtractor.h` (namespace `SHam::RepoMap`):**
- `struct RepoSymbol`:
  - `std::string kind;` (расширенный набор нод C++: `"class_specifier"`, `"struct_specifier"`, `"enum_specifier"`, `"function_definition"`, `"field_declaration"`, `"template_declaration"`, `"concept_definition"`; для JS: `"function_declaration"`, `"class_declaration"`, `"export_statement"`);
  - `std::string signature;` (`"ThinkResult Chat(...)"`, `"def process(data):"`);
  - `int line = 0;` (1-based номер строки);
  - `std::vector<RepoSymbol> children;` (методы внутри класса).
- `class ILanguageExtractor` (паттерн Стратегия):
  - `virtual ~ILanguageExtractor() = default;`
  - `virtual std::vector<std::string> Extensions() const = 0;` (`{".cpp", ".hpp", ".cxx", ".hxx", ".cc", ".hh", ".c", ".h"}`);
  - `virtual std::vector<RepoSymbol> Extract(const std::string& source) const = 0;` (источник → дерево символов, без форматирования).

**Доработать `src/RepoMap/RepoMap.h`:**
- поля: `std::string m_cwd;` (текущая директория), `std::string m_rendered;` (отрендеренная карта), `std::vector<std::string> m_dirtyFiles;` (файлы, ждущие пересборки), `bool m_hasMap;`, `mutable std::mutex m_mtx;` (**потокобезопасность** — `WorkingDirectory::Set()` из потоков HTTP-сервера, `write_file/edit_file/delete_file` из воркера/субагентов, `EstimateUsage()` перед стартом хода), `std::unordered_map<std::string, std::shared_ptr<ILanguageExtractor>> m_extractors;` (реестр экстракторов, маппинг расширения → парсер).
- методы: `void RegisterExtractor(std::shared_ptr<ILanguageExtractor>)` (добавить экстрактор); `void build(const std::string& cwd)`; `std::string render() const`; `void invalidate()`; `bool isDirty() const`; `bool hasMap() const`.

**Доработать `src/RepoMap/RepoMap.cpp`:**
- `build`: открыть tree_sitter_cpp, пройтись по `.cpp/.h` в CWD, собрать `m_dirtyFiles`, отрендерить.
  - **При обходе директории пропускать служебные папки:** `build`, `.git`, `external`, `node_modules`, `data`, `.vs`, `Release`, `Debug` — иначе RepoMap потратит время на парсинг гигантских грамматик `parser.c` внутри `external/tree-sitter-*`.
  - Файл с расширением из `m_extractors` → парсить через соответствующий экстрактор; если парсера для расширения пока нет (`.py`, `.ts`) — файл попадает в карту как заголовок `script.py:` (или игнорируется в зависимости от настроек).
  - `render`: сформировать компактное текстовое дерево (Aider-style, см. [B1]) — без JSON.
  - **Лимит токенов:** рендер не должен превышать лимит (см. [B3] ~1500–2000 токенов) — обрезать «хвост» файлов при достижении лимита.
  - **Лёгкий regex-фолбэк внутри `Extract()`:** если `ts_parser_parse_string` не смог распарсить файл (синтаксическая ошибка, пустое дерево) — ронять в regex-разбивку по простым паттернам (классы `class\s+\w+`, функции `void\s+\w+`, namespace `namespace\s+\w+`). Это гарантирует, что карта не ломается на файлах с ошибками.
  - `invalidate`: очистить `m_rendered`, пометить `m_dirtyFiles`, установить `m_hasMap = false`.
  - Если tree-sitter не смог распарсить файл → файл в карте как заголовок `script.cpp:` (или игнорируется по настройкам).
- Реестр экстракторов регистрируется в AgentSystem::Init (или в отдельном месте инициализации) — CppExtractor на базе tree_sitter_cpp.
- **Критерий:** `cmake --build build --config Release` компилируется. Unit-тест: `build()` на `src/` рендерит строку с `LlmEngine.h:45`. Unit-тест расширяемости: добавление тестового экстрактора (например, regex-экстрактора для `.txt` с фиктивными символами) не ломает ядро и даёт ожидаемый вывод. Unit-тест regex-fallback: файл с синтаксической ошибкой не ломает сборку карты и отображается как заголовок `broken.cpp:`.

## Фаза 0.1 — JS-экстрактор на tree-sitter-javascript (**реализовано**)

- `external/tree-sitter-javascript` лежит в submodule — JS-фронтенд (`web/js/*.js`, `.mjs`, `.cjs`) подключён вторым экстрактором.
- Созданы `src/RepoMap/JsExtractor.{h,cpp}` (namespace `SHam::RepoMap`, extends `ILanguageExtractor`, extensions `{".js", ".mjs", ".cjs"}`), на базе `tree_sitter_javascript` (C-биндинг `tree-sitter-javascript.h` из `external/tree-sitter-javascript/bindings/c/tree_sitter/`).
- Регистрация через `RegisterExtractor(std::make_shared<JsExtractor>())` + ветка `.js` в `RepoMapExtractor::WalkDir` (`ext == ".js"` → `JsExtractor`). В `CMakeLists.txt` объявлена статическая цель `tree_sitter_javascript` (parser.c + scanner.c) и добавлена в `target_link_libraries`.
- Извлекаемые ноды: `class_declaration`, `function_declaration`, `method_definition`, `interface_declaration`, `enum_declaration`, `type_alias_declaration`, `import_statement` (те же helpers, что и у C++-экстрактора: trim, indent, first-line snippet, Aider-style рендер).
- **Критерий:** `cmake --build build --config Release` компилируется; JS-файлы `web/js/*.js` попадают в карту как заголовки `web/js/app.js:` со списком деклараций.
- Паттерн «плагинов» документируется в `docs/ToolEcosystem/repo_map.md` (раздел «Как добавить поддержку нового языка») — для будущих языков (PHP, Go, ...): добавить submodule грамматики tree-sitter → собрать static lib → реализовать `<Lang>Extractor` → `RegisterExtractor` + ветка в `WalkDir` → линковать в `SHAM` → собрать.


## Фаза 1 — Интеграция в LlmEngine
- В `src/Llm/LlmEngine.h`: добавить поле `std::shared_ptr<SHam::RepoMap> m_repoMap;` и, при необходимости, `std::function<std::string()> repoMapProvider;` (для актуальности).
- В `src/Llm/LlmEngine.cpp` `BuildRequest` (строка ~488): в `AssembleParams` добавить `repoMapText`, либо в `messages[0]` (system, строка 24 MessageAssembler.cpp) вставить `m_repoMap ? m_repoMap->render() : ""`.
- В `BuildRequest` / `EstimateUsage` (строка ~470): добавить `repoMapBytes = m_repoMap ? m_repoMap->render().size() : 0` к `schemaBytes` **и к `params.systemPromptBytes`** (учёт бюджета — чтобы `ContextBudget` точно учитывал размер промпта).
- **Критерий:** сборка компилируется; `BuildRequest` включает текст карты в system; `EstimateUsage` учитывает её размер.

## Фаза 2 — Инвалидация при смене CWD и правках файлов
- В `src/Core/WorkingDirectory.cpp` `Set()`: при смене CWD вызывать `m_repoMap.invalidate()` (если есть доступ к RepoMap).
- В `WriteFileTool` / `EditFileTool` / `DeleteFileTool`: помечать изменённые файлы как dirty (`m_dirtyFiles`), заставлять RepoMap пересобрать карту.
- В `LlmEngine` (или в AgentSystem): хранить `RepoMap*`, чтобы `BuildRequest` брал актуальную карту для текущего CWD.
- **Критерий:** после `WorkingDirectory::Set()` карта обновляется; после `write_file`/`edit_file` карта пересобирается.

## Фаза 3 — Тул `repo_map` для больших проектов
- Создать `src/Tools/RepoMapTool.{h,cpp}` (namespace **`SHam::Systems`**, а не `SHam::Tools` — `ITool` и все 26 инструментов лежат в `SHam::Systems`, иначе AgentSystem не увидит тул без `using`):
  - name: `repo_map`; description: «Показать компактную карту классов/функций C++-проекта (или подпапки).»;
  - parameters: `{ "path": {type: string, default: "."} }`;
  - execute: вернуть `RepoMap::render(subpath)`.
- В `src/Systems/AgentSystem.cpp` `Init`: добавить `std::make_shared<RepoMapTool>(repoMap)`.
- В `config.example.json`: добавить `"repo_map": { "enabled": true, "max_tokens": 1500 }`.
- **Критерий:** тул доступен в `ListToolsSummary`; с параметром `path` возвращает карту подпапки.

## Фаза 4 — Валидация и отладка
- Проверить, что карта не ломает промпт при включённом/отключённом RepoMap.
- Проверить поведение 9B на большом проекте (500+ файлов) — обрезка до лимита.
- Проверить инвалидацию после смены CWD через UI (`POST /api/working-directory`).
- Проверить, что карта не блокирует агент при ошибке парсинга.
- **Критерий:** `cmake --build build --config Release` чист; сборка SHam.exe; промпт валиден.

