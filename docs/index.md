# Документация Smart Hammer (SHam)

Локальный автономный ассистент для программирования. Работает на твоём компьютере,
не отправляя код в облако (кроме веб-поиска, если задан ключ).

> Основное рабочее место — ветка **`dev`**. Ветка `main` — для релизов и тегов.

---

## Содержание

- [Требования](#-требования)
- [Структура проекта](#-структура-проекта)
- [Как настроить](#-как-настроить)
- [Как собрать](#-как-собрать)
- [Как запустить](#-как-запустить)
- [Конфигурация](#-конфигурация)
- [Веб-интерфейс и API](#-веб-интерфейс-и-api)
- [Релизы и CI](#-релизы-и-ci)
- [Ветки и Git](#-ветки-и-git)
- [Документация инструментов](#-документация-инструментов)
- [Roadmap развития](#obzor)

---

## 🖥 Требования

**ОС:** Windows 10/11, Linux, macOS.

- **Компилятор:** MSVC (Visual Studio 2022 с рабочей нагрузкой `C++ desktop development`) на Windows; gcc-12+/clang-14+ на Linux; Xcode (clang) на macOS.
- **CMake:** версия 3.16 или новее.
- **C++20** (включает поддержку `std::jthread`, `std::stop_token`).
- **Git** (для определения версии из тега).

> Проект собирается на всех платформах. Различий в коде `src/` нет —
> платформозависимости вынесены в `Core/Platform.cpp` и `WorkingDirectory.cpp`.
> CMakeLists.txt адаптирует линковку (OpenSSL для libssh2, Windows-библиотеки)
> под платформу.

---

## 📁 Структура проекта

```
SHam/
├── CMakeLists.txt          # точка сборки, настройки CPack/установки
├── build.bat               # скрипт сборки (Windows, по умолчанию x64 Release)
├── config.example.json     # шаблон конфига (НЕ в сборку)
├── config.json             # реальный конфиг (создай из примера)
├── app.manifest            # UTF-8 манифест для Windows
├── src/                    # основной C++-код
│   ├── Core/               # ядро приложения
│   ├── Tools/              # инструменты ассистента (файлы, память, ssh…)
│   ├── Memory/             # долговременная память (embedding + HNSW)
│   ├── Rag/                # retrieval-augmented generation
│   ├── RepoMap/            # карта структуры кода через tree-sitter
│   ├── Systems/            # подсистемы
│   ├── Events/             # события
│   ├── Llm/                # клиент LLM
│   └── main.cpp
├── web/                    # веб-интерфейс (HTML/JS/CSS)
├── external/               # сторонние зависимости (см. ниже)
├── data/                   # данные: chats, ltm (память), rag
└── SHam.exe                # скомпилированный результат (появляется в корне)
```

### Внешние зависимости (`external/`)

| Директория | Назначение |
|---|---|
| `external/spdlog` | логирование |
| `external/json` | парсинг JSON (nlohmann) |
| `external/cpp-httplib` | встроенный HTTP/WS-сервер |
| `external/libssh2` | SSH-клиент (статическая сборка поверх OpenSSL) |
| `external/tree-sitter*` | парсеры языков (C, PHP, JavaScript, Markdown) |
| `external/hnswlib` | векторный индекс для памяти/RAG |

Зависимости собираются автоматически CMake'ом.

---

## ⚙️ Как настроить

1. **Скопируй шаблон конфига:**

   ```bat
   copy config.example.json config.json
   ```

2. **Открой `config.json`** и заполни нужные поля. Основные:

   - `core.web_search_api_key` — ключ для инструментов веб-поиска (можно оставить пустым).
   - `llm` — **локальный LLM с совместимым с OpenAI API** (свой `base_url`).
   - `memory` — настройки долговременной памяти и embedder'а.
   - `ssh.servers` — список серверов для инструментов SSH (пользователь, хост, ключ).
   - `tools.default_enabled` / `tools.disabled` — какие инструменты доступны.
   - `log.file` и `log.level` — куда и в каком уровне писать логи.

   > ⚠️ `config.example.json` **не участвует в сборке** — только `config.json`.

3. **Папки данных создаются автоматически** при первом запуске:
   `data/chats`, `data/ltm` (память), `data/rag` (индексы).

---

## 🔨 Как собрать

### Быстрый способ (Windows)

Просто запусти двойным кликом:

```bat
build.bat
```

Скрипт сам выберет `x64` и тип `Release`.

### Сборка под Linux и macOS

Проект собирается одинаково на всех платформах. Скрипты `build_linux.sh`
и `build_macos.sh` автоматически подбирают компилятор (clang++/g++).

```bash
# Linux (сборка по умолчанию — Release, x86_64)
./build_linux.sh

# Отладка / конкретная архитектура
./build_linux.sh Debug
./build_linux.sh Release aarch64

# macOS (нужен Xcode для clang и SDK)
./build_macos.sh

./build_macos.sh Debug
./build_macos.sh Release arm64
./build_macos.sh Release x86_64
```

Или руками:

```bash
# Linux
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j "$(nproc)"

# macOS
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER="$(xcrun --find-clang++)"
cmake --build build --config Release -j "$(nproc)"
```

> ⚠️ Не используй `--clean-first`, `--fresh`, не удаляй папку `build`
> и `CMakeCache.txt` — сборку нужно вести инкрементально.
>
> Требуется компилятор C++20: gcc-12+ или clang-14+ (рекомендуется clang-16+).

### Готовый результат

- **Windows:** `.exe` появляется **в корне репозитория**.
- **Linux/macOS:** бинарь (`SHam`) появляется в `build-linux/` или `build-macos/`
  (а также в корне при ручной сборке).

### Установка (опционально)

CMake настроен через CPack:

- Windows: `NSIS` (установщик) и `ZIP`.
- Linux/macOS: `TGZ` / `DEB`.

```bash
cmake --install build
```

---

## ▶️ Как запустить

1. Скомпилируй проект (см. выше).
2. Запусти `SHam.exe` из корня репозитория.

Веб-интерфейс будет доступен по адресу, указанному в конфиге
(`http://host:8090`, по умолчанию `0.0.0.0:8090`).

### Полезные факты

- Рабочая директория приложения — корень проекта.
- Логи пишутся в `log.txt` (уровень из конфига).
- HTTP-сервер отдаёт веб-интерфейс из папки `web/`.
- WebSocket-канал — порт `8091` (путь `/ws`).

---

## ⚙️ Конфигурация (`config.json`)

Основные секции:

| Секция | Что настраивает |
|---|---|
| `app` | имя, версия, рабочая директория |
| `core` | ключ веб-поиска |
| `http` | HTTP-сервер (порт, root) |
| `llm` | LLM: `base_url`, `model`, `api_key`, `temperature` и т.д. |
| `memory` | долговременная память + embedder |
| `rag` | retrieval (по умолчанию выключен) |
| `mcp` | MCP-серверы |
| `ssh` | серверы SSH |
| `storage` | директория чатов |
| `tools` | список включённых/отключённых инструментов |
| `ws` | WebSocket (порт, путь) |

> Примеры значений LLM, памяти и SSH — в `config.example.json`.
> LLM и embedder должны быть **совместимы с OpenAI API** (`base_url` указывает
> на локальный бэкенд, например самодостаточную модель).

---

## 🌐 Веб-интерфейс и API

- **HTTP:** `http://localhost:8090` — веб-приложение (из `http.root`, по умолчанию `web/`).
- **WebSocket:** `ws://localhost:8091/ws` — канал для живого взаимодействия.

Два интерфейса:

| Папка | Что это | Как пользоваться |
|---|---|---|
| `web/` | лёгкий интерфейс на чистом HTML/JS/CSS | отдаётся по умолчанию (`http.root = "web"`) |
| `frontend/` | интерфейс на **Vue 3 + Vite**: чат со стримингом, блок «Размышления», шаги инструментов с подтверждением (HITL), дерево папок чатов, менеджер инструментов, редактор настроек `config.json`, метрика контекста, тёмная/светлая тема | `cd frontend && npm install && npm run build`, затем `"http": {"root": "frontend/dist"}` в `config.json` и перезапуск; для разработки — `npm run dev` (прокси на 8090/8091). Подробности — в `frontend/README.md` |

### Доступные инструменты ассистента

`read_file`, `edit_file`, `write_file`, `list_dir`, `run_command`,
`search_text`, `file_glob_search`, `memory`, `github`, `web_search`, `browse_web`,
`delegate_task`, `ssh`, `repo_map`, `get_time`, `delete_file` и др.
Их можно включать/выключать в `tools.default_enabled` / `tools.disabled`.

---

## 📦 Релизы и CI

- Автоматическая сборка релизов — `.github/workflows/release.yml`.
- Триггерится **пушем тега** вида `vX.Y.Z` (например, `v0.3.0`).
- Сборка на `windows-latest`, `ubuntu-latest`, `macos-latest`.
- Версия берётся из тега Git; по умолчанию `0.2.0`, если тегов нет.

Чтобы выпустить релиз:

```bat
git tag vX.Y.Z
git push origin vX.Y.Z
```

---

## 🌿 Ветки и Git

| Ветка | Назначение |
|---|---|
| `main` | релизы, теги, стабильные версии |
| `dev` | **основная** рабочая ветка для разработки |
| `feature-*` | устарело, больше не используется |

Рекомендуемый поток: разработка в `dev` → ревью → merge в `main` → тег `vX.Y.Z`.
