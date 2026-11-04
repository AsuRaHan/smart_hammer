# SHam — Smart Hammer

ИИ-агент **Smart Hammer** — десктопное приложение на C++20 (Windows), которое помогает разработчику работать с проектом. Агент читает и пишет файлы, запускает команды, управляет рабочей директорией, ищет по коду, ведёт диалоги, помнит контекст между сессиями и умеет «доставать» знания из исходников проекта (RAG).

Интерфейс — вебка с чатом (WebSocket), который подключается к рабочему каталогу проекта и управляет агентом.

---

## ✨ Возможности

- **Работа с файлами** — чтение, запись, редактирование (`ReadFile`, `WriteFile`, `EditFile`), поиск по дереву (`ListDir`, `FileGlobSearch`), поиск по содержимому (`Grep`).
- **Работа с кодом** — парсинг синтаксиса на основе [tree-sitter](https://tree-sitter.github.io/) (C/C++/Markdown/CSS/JavaScript).
- **Запуск команд** — `RunCommand`, `Wait`, управление рабочей директорией (`WorkingDirectory`).
- **Интеграция с GitHub** — `GitHubTool`.
- **Поиск в интернете** — `WebSearchTool`.
- **Долговременная память** — агент запоминает заметки, связывает их в граф, категоризирует и ищет по векторам (HNSW) + ключевым словам.
- **RAG (Retrieval-Augmented Generation)** — индексация исходников проекта и поиск по ним при ответе.
- **MCP** — подключение внешних MCP-серверов.
- **Веб-интерфейс чата** — стриминг ответов, drag&drop изображений, история чатов, темы, метрика заполнения окна контекста.
- **Настройки** — JSON-конфигурация (LLM, память, RAG, MCP, сети, логирование).

---

## 🏗️ Архитектура

Проект построен по паттерну **Entity-Component-System (ECS-lite)**. Главный цикл приложения тикает с фиксированным шагом и разгребает события; вся логика разбита на независимые **системы** (`Core::System`).

```
main.cpp
  └─ Core::Application
       ├─ Init():  CLI → Config → Log → WorkingDirectory → Systems → InitAll()
       └─ Run():   фиксированный тик-цикл (60 FPS по умолчанию)
                    ├─ Tick(): Dispatch(события) + TickAll(систем)
                    └─ Render(): sleep
```

**EventBus** — потокобезопасная шина: сетевые потоки только *публикуют* события (`Emit`), хендлеры всегда выполняются на **главном потоке** (`Subscribe`/`Dispatch`).

### Основные подсистемы

| Подсистема | Папка | Ответственность |
|------------|-------|-----------------|
| **Core** | `src/Core/` | `Application`, `Config`, `EventBus`, `SystemManager`, `Log`, `Platform`, `WorkingDirectory` |
| **Systems** | `src/Systems/` | `ChatStore`, `HttpServer`, `WebSocketServer`, `AgentSystem`, `MemorySystem`, `McpClient`, `ContextMeter`, `RagSystem` |
| **Llm** | `src/Llm/` | `LlmEngine` (оркестратор), `LlmEngineFactory`, `HttpTransport`, `SseParser`, `ContextBudget`, `MessageAssembler`, `ToolRegistry`, `ToolExecutor`, бэкенды |
| **Tools** | `src/Tools/` | Инструменты агента (файлы, команды, git, github, web, память, RAG, MCP) |
| **Memory** | `src/Memory/` | Долговременная память (SOLID: фасад + слои) |
| **Rag** | `src/Rag/` | RAG: индексация и поиск по исходникам (legacy-эталон) |

---

## 📁 Структура проекта

```
SmartHam/
├── CMakeLists.txt            # сборка (C++20, tree-sitter, хедеры)
├── build.bat                 # быстрая сборка (Release, x64)
├── install_modules.bat       # клонирование git-субмодулей
├── app.manifest              # UTF-8 манифест для Windows
├── config.json               # конфигурация приложения
├── config.txt                # резервная копия конфига
├── src/                      # исходный код C++
│   ├── main.cpp
│   ├── Core/                 # ядро, конфигурация, лог, EventBus, системы
│   ├── Systems/              # ECS-системы
│   ├── Llm/                  # LLM-оркестратор и бэкенды
│   ├── Tools/                # инструменты агента
│   ├── Memory/               # долговременная память
│   ├── Rag/                  # RAG
│   └── Events/               # события
├── web/                      # веб-интерфейс (HTML/JS/CSS)
│   ├── index.html
│   ├── css/
│   └── js/
├── external/                 # зависимости (git-субмодули)
├── data/                     # данные (чаты, память, RAG-индексы)
├── doc/                      # документация
├── log.txt                   # лог запуска
└── README.md
```

Подробнее о модулях:
- [`src/Memory/README.md`](src/Memory/README.md) — долговременная память
- [`src/Llm/README.md`](src/Llm/README.md) — LLM-оркестратор
- [`doc/`](doc/) — планы и описание работ

---

## 🛠️ Требования

- **Windows 10/11**
- **Visual Studio** (Build Tools 2022 или новее) с **MSVC** и генератором **v144** (`v144`)
- **CMake 3.16+**
- **Git** (для клонирования субмодулей)
- **LLM-сервер** OpenAI-совместимого API (`base_url` в `config.json`, по умолчанию `http://localhost:8080`)

> Подсказка по VS: в *Configurations* выберите `v144` (VS 2022).

---

## 📦 Установка зависимостей

Зависимости хранятся как **git-субмодули** в `external/`. Если они отсутствуют (пустые директории), клонируйте их:

```bat
install_modules.bat
```

или вручную:

```bat
git submodule update --init --recursive
```

Список: `spdlog`, `nlohmann/json`, `cpp-httplib`, `hnswlib`, `tree-sitter`, `tree-sitter-cpp`, `tree-sitter-markdown`, `tree-sitter-css`, `tree-sitter-javascript`.

---

## 🏃 Сборка и запуск

**Сборка (командная строка):**

```bat
build.bat
```

или вручную:

```bat
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -A x64
cmake --build build --config Release
```

Готовый `SHam.exe` появится в корне проекта (см. `CMakeLists.txt`).

**Запуск:**

- Просто запустить `SHam.exe`.
- Указать рабочую директорию:
  ```bat
  SHam.exe -wd "D:\work\proj"
  ```
  или позиционно:
  ```bat
  SHam.exe "D:\work\proj"
  ```

Откроется веб-интерфейс. При запуске также стартовать веб-сервер:

```bat
start http://localhost:8090
```

---

## ⚙️ Конфигурация

Конфигурация — JSON-файл `config.json` (путь относительно каталога приложения). Основные разделы:

| Раздел | Назначение |
|--------|------------|
| `app` | имя, версия, рабочая директория |
| `core` | ключ для поиска в интернете |
| `http` | веб-сервер (порт 8090, корень `web`) |
| `llm` | LLM: `base_url`, `api_key`, `model`, параметры генерации, `system_prompt` |
| `memory` | долговременная память: `enabled`, `dir`, эмбеддер, HNSW, гибридный поиск |
| `rag` | RAG: `enabled`, индексация, эмбеддер |
| `mcp` | MCP-серверы (включить `enabled`) |
| `storage` | каталог чатов (`data/chats`) |
| `ws` | WebSocket-сервер (порт 8091, путь `/ws`) |
| `log` | файл лога и уровень (`trace`/`debug`/`info`/...) |
| `realtime` | фиксированный шаг тика (`tick_hz`, `max_frame_ms`) |

Пример:

```json
{
  "llm": {
    "enabled": true,
    "base_url": "http://localhost:8080",
    "api_key": "sk-...",
    "model": "Ornith-1.5-9B",
    "n_ctx": 262144,
    "system_prompt": "Ты — Smart Hammer AI-ассистент!..."
  }
}
```

---

## 🧰 Технологии

- **Язык:** C++20 (C11 для ядра tree-sitter)
- **Сборка:** CMake 3.16+
- **Логирование:** [spdlog](https://github.com/gabime/spdlog)
- **JSON:** [nlohmann/json](https://github.com/nlohmann/json)
- **HTTP/WebSocket:** [cpp-httplib](https://github.com/yhirose/cpp-httplib)
- **Векторные индексы:** [hnswlib](https://github.com/nmslib/hnswlib)
- **Парсинг кода:** [tree-sitter](https://github.com/tree-sitter/tree-sitter) + грамматики (C/C++/Markdown/CSS/JS)
- **Платформа:** Windows (MSVC, манифест UTF-8)

---

## 🗂️ Организация кода

- **Имена пространств:** `Core::`, `SHam::Systems`, `SHam::Llm`, `SHam::Memory`, `SHam::Rag`, `SHam::Tools`, `SHam::Events`.
- **Системы** наследуются от `Core::System` и регистрируются в `SystemManager` (порядок регистрации = порядок `Init`/`Tick`, `Shutdown` — в обратном порядке).
- **Инструменты** — классы, наследующие `ITool`, собираются в `AgentSystem`/`LlmEngine`.
- **Память** — фасадная архитектура по принципам **SOLID**: отдельный интерфейс и реализация для каждого слоя (`IMemory` → `MemoryFacade`, `IMemoryStorage` → `AppendOnlyStorage`, `IMemoryIndex` → `HnswIndex`, `IMemoryLinker` → `MemoryLinker`, `ICategorizer` → `AutoCategorizer`, `ILifecycleManager` → `MemoryLifecycle`, `IEmbeddingProvider` → `Null`/`Remote`).

---

## 📊 Хранение данных

Данные хранятся в `data/`:

```
data/
├── chats/       # история диалогов
├── ltm/         # долговременная память (заметки, эмбеддинги, индексы)
└── rag/         # RAG-индексы
```

---

## 🧪 Документация

- [`src/Memory/README.md`](src/Memory/README.md) — архитектура долговременной памяти
- [`src/Llm/README.md`](src/Llm/README.md) — LLM-оркестратор и декомпозиция
- [`doc/`](doc/) — планы работ и спецификации

---

## 🚧 Статус

Проект находится в активной разработке. В README-файлах модулей описаны фазы развития: внутренние ссылки/теги/статусы памяти (✅ реализовано), версионность (🔄 частично), подключение к git (📋), смарт-поиск и визуализация графа (📋).

---

## ⚠️ Примечание

Агент может ошибаться — проверяйте важную информацию.
