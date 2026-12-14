# CONFIGURATION_AND_SETUP.md — сборка, настройка и конфигурация

## 1. Требования

- **CMake** 3.20+ и **C++20** компилятор (MSVC 19.35+, GCC 11+, Clang 15+).
- **nlohmann/json** (header-only, в `external/`).
- **hnswlib** (`external/hnswlib/hnswlib.h`) — для HNSW-индекса памяти и RAG.
- **tree-sitter** (`tree_sitter/api.h`, `tree_sitter-cpp.h`) — синтаксический парсинг
  для чанкинга файлов проекта.
- **cpp-httplib** (`external/httplib.h`) — HTTP- и WebSocket-сервер.
- **llama-server** или любой OpenAI-совместимый endpoint — для LLM.

### Сборка

```cmake
cmake -S . -B build -G "Visual Studio 17 Win64" -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

На Linux/macOS:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

После сборки точка входа — `main.cpp` → `Core::Application`. Запуск: бинарник
`SHam.exe` (или собранная версия).

### CLI-аргументы

- **positional-папка** — переключает рабочую директорию процесса.
- `-wd «path»` / `--working-directory «path»` / `--working-directory=path` /
  `-wd path` — то же, что и positional-папка.

Рабочая директория переключается в `Application::Init` (`m_workingDir.Set(...)`),
приоритет над конфигом.

---

## 2. Запуск и серверы

- **LLM:** `llm.base_url = localhost:8080` (или свой endpoint).
- **HTTP-интерфейс** (`http.enabled`, `http.host=0.0.0.0`, `http.port=8080`,
  `http.root=web`) — веб-интерфейс на `http://localhost:<port>/`.
- **WebSocket** (`ws.enabled`, `ws.host`, `ws.port=8081`, `ws.path=/ws`) — realtime-
  стриминг ответа на `ws://localhost:<port>/ws`.
- **Realtime:** `realtime.tick_hz=60`, `realtime.max_frame_ms=250`.
- **Лог:** `log.level=trace`, `log.file=log.txt`.
- **Хранение:** `storage.chats_dir=data/chats`.
- **MCP:** `mcp.enabled=false`, `mcp.servers=[{id,url}]`.

> **Примечание о портах.** В памяти разработчика зафиксированы значения
> `http.port=8090`, `ws.port=8091`, но субагент прочёл исходники и указал
> `http.port=8080`, `ws.port=8081`. Порты могут отличаться от версии к версии —
> сверьтесь с `Config.cpp`/`HttpServer.cpp`/`WebSocketServer.cpp` и с фактически
> работающим бинарником.

---

## 3. Конфигурация (`config.json`)

Конфиг живёт **рядом с exe** (`Config::Home = Platform::ExecutableDir()`, **не CWD**).
Это сделано намеренно: при смене рабочей директории агента конфиг/чаты/логи/веб-
интерфейс не теряются. Путь к конфигу всегда относительно `ExeDir`.

`config.json` намеренно **не входит в репозиторий** (`.gitignore`) — это локальный
файл с реальными ключами и паролями. В документации ниже все примеры используют
заглуши (`your_key_here`, `<your-endpoint>`, и т.п.).

Порядок построения конфига в `Application::Init`:

1. `ParseCommandLine(args)` — CLI-папка/`-wd` → `m_workingDir.Set(...)`.
2. `m_config = make_unique<Config>(ExeDir/config.json)`, затем `ApplyDefaults()`
   (встраивает заводские значения).
3. `m_config->Load()` — если файла нет → `Save()` с дефолтами; иначе читает через
   ifstream, `m_data.merge_patch(fileData)` (RFC 7396: объекты мержатся рекурсивно,
   примитивы/массивы заменяются), затем `Save()` (новые дефолты попадут в файл).
4. `m_workingDir.ApplyFromConfigJson(m_config->Raw(), m_config->Home())` — секция
   `app.working_directory`.
5. читает `realtime.tick_hz` / `realtime.max_frame_ms` → `kFixedDt`, `kMaxFrameTime`.

### Секции конфига

| Секция | Назначение | Ключевые ключи |
|---|---|---|
| `app` | работа | `working_directory` (опц.), `name` |
| `core` | ядро | (см. `Core::System`) |
| `http` | HTTP-интерфейс | `enabled` (true), `host` (`0.0.0.0`), `port` (8080), `root` (`web`) |
| `tools` | инструменты | `default_enabled` (14 тулов), `disabled` (`[]`) |
| `ssh` | SSH-тул | `enabled`, `servers` |
| `llm` | LLM-движок | `enabled`, `backend`, `base_url`, `model`, `api_key`, `max_tokens`, `max_tool_iterations`, `temperature`, `system_prompt` |
| `log` | логгер | `level` (`trace`), `file` (`log.txt`) |
| `memory` | долгосрочная память | `enabled` (true), `dir` (`data/ltm`), `recall_k`, `default_category`, `compaction` |
| `rag` | поиск по проекту | `enabled` (false), `index.dir` (`data/rag`) |
| `mcp` | MCP-тулы | `enabled` (false), `servers` (`[{id,url}]`) |
| `realtime` | фиксированный таймстеп | `tick_hz` (60), `max_frame_ms` (250) |
| `storage` | хранение | `chats_dir` (`data/chats`) |
| `ws` | WebSocket | `enabled`, `host`, `port` (8081), `path` (`/ws`) |

### Полный список секций (из `Config.cpp` `ApplyDefaults`)

`app`, `core`, `http`, `tools`, `ssh`, `llm`, `log`, `memory`, `rag`, `mcp`,
`realtime`, `storage`, `ws`.

### Управление инструментами

- **`tools.default_enabled`** — стартовый включённый набор (14 тулов, строго совпадают
  с `ITool::getName()`):

  `browse_web, delegate_task, delete_file, edit_file, file_glob_search, get_time,
  github, search_text, list_dir, memory, read_file, run_command, web_search, write_file`.

- **`tools.disabled`** — жёсткий бан (`[]` по умолчанию = тулы вообще не регистрируются).

- Тулы в коде, но **не** в `default_enabled` (регистрация зависит от
  `default_enabled`/`disabled`): `working_directory`, `grep`, `wait`, `rag`.

- **`manage_tools`** (управление инструментами) нельзя выключить — защита в `ToolRegistry`.

- Переключение через API: `POST /api/tools/enable`, `POST /api/tools/disable`,
  `GET /api/tools`. Через UI: `web/tools.html` + `tools-page.js`.

---

## 4. LLM-движок

### Подключение llama-server / OpenAI-совместимого API

`LlmEngineFactory::Create(cfg, tools, mcpClients, stop)` выбирает бэкенд по
`llm.backend`:

- **`openai`** (дефолт) → `OpenAiCompatBackend` — `/v1/chat/completions` + Bearer.
  Подходит llama-server, Ollama (с `/v1`), любой OpenAI-совместимый endpoint.
- **`anthropic`** → `AnthropicBackend` — `/v1/messages`, заголовок `x-api-key`.
- **`generic`** → `GenericHttpBackend` — произвольный `Endpoint` (method, url, headers).
- неизвестный → fallback на `openai` + предупреждение в лог.

Пример подключения llama-server:

```json
{
  "llm": {
    "enabled": true,
    "backend": "openai",
    "base_url": "http://localhost:8321/v1",
    "model": "llama-3.1-8b-instruct",
    "api_key": "EMPTY",
    "max_tokens": 4096,
    "max_tool_iterations": 1000,
    "temperature": 0.7,
    "system_prompt": "Ты полезный ассистент."
  }
}
```

`api_key` для локального llama-server часто не требуется (`"EMPTY"` или `""`). Для
`bad JSON arguments` и `old_string not found` в результатах тулов движок добавляет
подсказку в тело tool-сообщения (не как system в середину — иначе Ollama/llama.cpp
падает с HTTP 500).

### Ключевые параметры `llm`

| Ключ | Назначение | Дефолт |
|---|---|---|
| `enabled` | вкл/выкл движка | true |
| `backend` | `openai` / `anthropic` / `generic` | `openai` |
| `base_url` / `endpoint` | адрес endpoint | `localhost:8080` |
| `model` | модель | — |
| `api_key` | ключ авторизации (Bearer / x-api-key) | — |
| `system_prompt` | системное сообщение (в начале массива) | — |
| `max_tokens` | лимит токенов в ответе | 262144 |
| `max_tool_iterations` | лимит итераций tool-calls | 1000 |
| `temperature`, `topK`, `topP`, `minP`, `repeatPenalty`, `presencePenalty`,
  `frequencyPenalty`, `seed`, `repeatLastN` | сэмплинг | — |
| `nCtx` | размер контекста (для бюджета) | 262144 |
| `safetyMargin` | запас токенов | 4000 |
| `loopDetectorEnabled` | вкл. LoopDetector | — |
| `vision` | multimodal (вложения как image_url) | — |

### Контроль модели

- **`ContextBudget`** — урезает историю и stub-ит tool-результаты под `nCtx - maxTokens -
  safety`.
- **`LoopDetector`** — ловит зацикливание в reasoning/выводе (char-spam, block-repeat,
  line-repeat, word-ngram).
- **автопинок (auto-kick)** — при зацикливании чистит 2 последних сообщения и эскалирует
  сэмплинг до 4-х попыток.
- **`m_abort` / `stop_token`** — ручная отмена хода.

### Embedding для памяти

- RAG и Memory по умолчанию используют **remote-эмбеддеры** (Ollama/OpenAI-совместимый,
  `default http://127.0.0.1:11434/v1`, модель `nomic-embed-text`).
- Режим `kNone` — детерминированный хэшированный фолбэк (без реальных эмбеддингов).
- Кэш эмбеддингов: LRU 1024 записи, без TTL.

---

## 5. Хранение данных

- **Чаты:** `storage.chats_dir = data/chats`. `ChatStore` пишет per-chat JSON
  (`data/chats/<id>.json`), вложения — как текст data-URL
  (`data/chats/uploads/<chatId>/<id>.txt`).
- **Память (LTM):** `memory.bin` (magic `0x4D544D31` = 'MTM1'). Append-only storage с
  компактификацией (`rewrite_all_locked`).
- **RAG-индекс:** `chunks.bin` (magic 'RAGC') + `files.bin` (magic 'RAGF') в
  `data/rag/` (по `rag.index.dir`). Пока неактивен (комментарий в `Application.cpp`,
  `rag.enabled=false`).
- При загрузке конфига: если файла нет → создаётся с дефолтами.

---

## 6. Обновление и сброс конфига

- **Частичное обновление:** `POST /api/config` — `{ключи...}` мержится через
  `merge_patch` (RFC 7396). Неизвестные ключи → 400 `{unknown_key_X}`.
- **Экспорт:** `GET /api/config/export` — raw JSON + `Content-Disposition: attachment`.
- **Импорт:** `POST /api/config/import` — JSON-объект.
- **Сброс:** `GET /api/config/reset` → `ApplyDefaults()`.

> **Важно:** конфиг намеренно не входит в репозиторий. Все примеры здесь используют
> заглуши вместо реальных ключей и паролей.
