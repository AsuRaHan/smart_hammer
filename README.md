# SHam — Smart Hammer

Realtime-приложение на C++20 с веб-интерфейсом, LLM-агентом, локальными инструментами и MCP-интеграцией.

ИИ-агент **Smart Hammer** помогает разработчику работать с проектом: читает и пишет файлы, запускает команды, управляет рабочей директорией, ведёт диалоги с поддержкой стриминга reasoning-шагов.

---

## Возможности

### Ядро
- **C++20** + **CMake** — чистая архитектура без сторонних фреймворков (кроме библиотек ниже).
- **Application** — единая точка входа. Игровой цикл с фиксированным `dt`, парсинг командной строки, управление рабочей директорией.
- **EventBus** — события между компонентами.
- **WorkingDirectory** — изоляция рабочей директории: все относительные пути резолвятся относительно «дома» (директория с `SHam.exe`), с защитой от выхода за пределы (`..`).

### Слои
- **Core** — `Application`, `Config`, `EventBus`, `System`, `SystemManager`, `WorkingDirectory`.
- **Systems** — `ChatStore`, `HttpServer`, `WebSocketServer`, `AgentSystem`, `LlmClient`, `McpClient`, `Tools/*`.
- **Events** — `ChatEvents`.

### Веб-интерфейс
- Ванильный **HTML/CSS/JS** — без фреймворков.
- Общение с бэкендом через **WebSocket** (`/ws`).
- **Стриминг** ответов: обычный текст и reasoning-шаги (серым блоком) отображаются по отдельности.
- Маркдаун (`marked`) + санитизация (`DOMPurify`).

### LLM-агент
- Запросы к **OpenAI-совместимому API** со `stream=true`, парсинг **SSE**.
- Поддержка `reasoning_content` (Ornith-1.5, DeepSeek-R1 и подобные).
- Выполнение **tool_calls**, повторение до финального ответа.

### Локальные инструменты
Агент работает только внутри корня проекта — без выхода наружу:
`get_time`, `read_file`, `write_file`, `list_dir`, `edit_file`, `delete_file`, `run_command`, `github`, `working_directory`.

### MCP-интеграция
- **SSE-транспорт**. Инструменты MCP автоматически подмешиваются к локальным; **локальные приоритетнее** при конфликте имён.

### Управление рабочей директорией
Рабочую директорию можно менять тремя способами — все три ведут к одному механизму `WorkingDirectory::Set`:
1. **Командная строка:** `SHam.exe "D:\work\proj"` или `SHam.exe -wd "D:\work\proj"`.
2. **Веб-интерфейс** — блок «Рабочая директория» в сайдбаре.
3. **HTTP API:** `POST /api/working-directory` с телом `{"path": "D:\work\proj"}`.
4. **Агентный инструмент** `working_directory` — агент запрашивает у модели параметр `path` и переключает CWD.

---

## Технологии

| Компонент | Библиотека |
|-----------|-----------|
| Логирование | [spdlog](https://github.com/gabime/spdlog) |
| JSON | [nlohmann/json](https://github.com/nlohmann/json) |
| HTTP/WS | [cpp-httplib](https://github.com/yhirose/cpp-httplib) |

LLaMA.cpp (локальный LLM) — опционально, выключено по умолчанию.

---

## Сборка

### Требование
- **Visual Studio 2022** (с C++ C++20/23) или **CMake ≥ 3.16**.

### Через CMake
```bat
cmake -S . -B build
cmake --build build
```

### Через Visual Studio
Открыть `build\SHam.sln` и нажать **F5** или **F7**.

### Быстрая сборка
```bat
build.bat
```

### Внешние зависимости
Библиотеки лежат в `external/` (Vcpkg). CMake подключает их через `add_subdirectory`.

---

## Запуск

1. Соберите проект (`build/SHam.sln` или CMake).
2. Запустите `SHam.exe`.
3. Откройте в браузере: **http://localhost:8090**

Настройки в `config.json`:
- `http` — HTTP-сервер (порт `8090`, root `web`).
- `ws` — WebSocket-сервер (порт `8091`, путь `/ws`).
- `llm` — API-ключ, `base_url`, `model`, токенов.
- `mcp` — SSE-сервер для инструментов MCP.
- `log` — файл логов и уровень.
- `storage` — директория чатов (`data/chats`).

---

## API

### HTTP
- `GET /` — главная страница веб-интерфейса.
- `POST /api/working-directory` — переключить рабочую директорию. Тело: `{"path": "D:\work\proj"}`. Ответ: `{"ok": true, "cwd": "..."}` или `{"ok": false}` / `{"error": "..."}`.

---

## Структура

```
src/
├── Core/          # Application, Config, EventBus, System, SystemManager, WorkingDirectory, Platform
├── Events/        # ChatEvents
├── Systems/       # ChatStore, HttpServer, WebSocketServer, AgentSystem, LlmClient, McpClient, Tools/*
├── Tools/         # Локальные инструменты агента (ITool + конкретные инструменты)
└── main.cpp       # Точка входа
web/               # Веб-интерфейс (HTML/CSS/JS)
```

---

## Лицензия

Приватный проект.
