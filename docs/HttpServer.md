# Класс `SHam::Systems::HttpServer`

Веб-сервер на **httplib** (cpp-httplib). Служит для веб-интерфейса: отдаёт статику (`web/`),
монтирует `/uploads` (картинки чатов), и предоставляет REST API для управления чатами,
конфигурацией и рабочей директорией. Работает в отдельном потоке (`jthread`).

> Регистрация — **второй** в `Application::Init`, после `ChatStore` (который API использует).

Пространство имён: `SHam::Systems`.

---

## Обзор

```
HttpServer (final : System)
  Init(ctx)              → конфиг → mount / (web) + /uploads → API-роуты → bind_to_port → jthread
  Shutdown()             → stop() + join()
  Host() / Port()        → доступ к настройкам
└─ m_server (unique_ptr<httplib::Server, HttpServerDeleter>)
   m_thread (jthread, listen loop)
   m_root, m_host, m_port, m_cfg, m_systems
```

### Роль в архитектуре

`HttpServer` — мост между веб-интерфейсом (браузер) и бэкендом. Отдаёт статику
(интерфейс), монтирует `/uploads` (картинки чатов), и предоставляет REST API:
`/api/health`, `/api/config`, `/api/working-directory`, `/api/chats`.

---

## Методы

| Метод | Назначение |
|-------|------------|
| `bool Init(Core::SystemContext& ctx)` | Инициализация: конфиг, mount, API-роуты, bind, поток. |
| `void Shutdown()` | Останавливает сервер и ждёт поток. |
| `const std::string& Host() const` | Хост (`http.host`, дефолт `0.0.0.0`). |
| `int Port() const` | Порт (`http.port`, дефолт `8080`). |

---

## HTTP API

| Метод | Путь | Назначение |
|-------|------|------------|
| `GET` | `/api/health` | Health-check: `{"status":"ok"}`. |
| `GET` | `/api/config` | Возвращает весь конфиг как JSON (для модального окна настроек). |
| `POST` | `/api/config` | Частичное обновление настроек из UI (точечные ключи). |
| `GET` | `/api/working-directory` | Текущая рабочая директория агента. |
| `POST` | `/api/working-directory` | Смена рабочей директории агента из UI. |
| `GET` | `/api/chats` | Список чатов. |
| `POST` | `/api/chats` | Создание чата. |
| `GET` | `/api/chats/:id` | История чата (все сообщения). |
| `GET` | `/api/chats/:id/messages?before=&limit=` | Cursor-based pagination (бесконечная прокрутка). |
| `DELETE` | `/api/chats/:id` | Удаление чата. |
| `GET` | `/` (static) | Статика из `web/` (интерфейс). |
| `GET` | `/uploads/*` | Картинки чатов (из `data/chats/uploads`). |

---

## Внутренние детали

### `Init(ctx)`

1. **Конфиг:** `m_host = http.host` (дефолт `0.0.0.0`), `m_port = http.port` (дефолт `8080`).
   Если `http.enabled == false` — `return true` (сервер не стартует).
   Если `port <= 0 || port > 65535` — ошибка, `return false`.
2. **Mount статики:** `m_root = http.root` (дефолт `web`). Если директория —
   `set_mount_point("/", root)`.
3. **Mount uploads:** `/uploads` → `data/chats/uploads` (картинки чатов).
4. **`m_cfg = &ctx.config`** — захват владного рефа конфига **один раз** в `Init`
   (до возврата из `InitAll`). Config — member `Application`, живёт всю жизнь.
   > **Важно:** НЕ брать реф от локального `ctx` в `InitAll()` — он умирает сразу.
   > Хендлеры живут дольше и выполняются с другой нити → dangling pointer (UB).
5. **API-роуты** (см. ниже).
6. **Bind:** `bind_to_port(m_host, m_port)`. Если не удалось — `m_server.reset()`, `return false`.
7. **Поток:** `m_thread = jthread([&] { m_server->listen_after_bind(); })`.

### Методы хендлеров

#### `GET /api/health`

```cpp
nlohmann::json j = {{"status", "ok"}};
res.set_content(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
```

#### `POST /api/config`

Частичное обновление настроек из UI. Тело — объект «точечные ключи»
(`{"log": {"level": "info"}}`).

**Логика:**
1. Парсит JSON. Если не объект — `400 expected_object`.
2. **Валидация:** каждый переданный ключ должен существовать в дереве конфига
   (`m_cfg->Has(key)`). Если нет — `400 unknown_key_<key>`.
3. **Применение:** `Set(key, val)` для каждого ключа (тип берётся из JSON).
4. **Единая запись:** `m_cfg->Save()`. Если не удалось — `500 save_failed`.

> **Важно:** `Set()` молча создаёт промежуточные узлы, поэтому сначала проверяем
> каждый ключ на существование (`Has`), чтобы не засорять дерево случайными значениями из UI.

#### `GET /api/config`

```cpp
nlohmann::json j = m_cfg ? m_cfg->Raw() : nlohmann::json::object();
res.set_content(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
```

#### `POST /api/working-directory`

Смена рабочей директории агента из UI. Путь относительный от «дома» (exeDir) либо абсолютный.

```cpp
// ВАЖНО: WorkingDirectory — НЕ система, поэтому Get<WorkingDirectory>() == nullptr.
// ctx.workingDirectory — ЧЛЕН локального ctx из InitAll(); по нему нельзя брать реф (ctx умирает).
auto wd = &m_systems->WorkingDir();   // берём реф-член SystemManager (живёт всё время).
m_server->Post("/api/working-directory", [this, wd](...) {
    // target = body["path"]
    if (target.empty()) { res.status = 400; /* empty_path */ return; }
    const auto home = wd->ExeDir();
    const bool ok = wd->Set(target, home);
    if (ok) { res.status = 200; /* {"ok":true, "cwd":...} */ }
    else     { res.status = 400; /* {"ok":false} */ }
});
```

> **Важно:** `WorkingDirectory` — не система (не наследуется от `Core::System`), поэтому
> `m_systems->Get<Core::WorkingDirectory>()` всегда возвращает `nullptr`. Берём реф-член
> `SystemManager::WorkingDir()`.

#### `GET /api/working-directory`

Возвращает текущую рабочую директорию агента.

#### `GET /api/chats`

Список чатов:
```cpp
auto* store = m_systems->Get<Systems::ChatStore>();
nlohmann::json arr = nlohmann::json::array();
for (auto& c : store->List()) {
    arr.push_back({{"id", c.id}, {"title", c.title},
                   {"updated_at", c.updated_at}, {"message_count", c.message_count}});
}
res.set_content(nlohmann::json{{"chats", arr}}.dump(), "application/json");
```

#### `POST /api/chats`

Создание чата:
```cpp
std::string title = "Новый чат";
if (!req.body.empty()) {
    auto j = nlohmann::json::parse(req.body);
    title = j.value("title", title);
}
std::string id = store->Create(title);
auto chat = store->Get(id);
nlohmann::json out = {{"id", id}, {"title", chat ? chat->title : title}};
res.status = 201;
```

#### `GET /api/chats/:id`

История чата (все сообщения):
```cpp
std::string id = req.matches[1];
auto chat = store->Get(id);
if (!chat) { res.status = 404; /* not_found */ return; }
nlohmann::json msgs = nlohmann::json::array();
for (const auto& m : chat->messages)
    msgs.push_back(MessageToJson(m, "/uploads/"));
```

#### `GET /api/chats/:id/messages?before=&limit=`

Cursor-based pagination для бесконечной прокрутки истории:
```cpp
std::string before;
std::size_t limit = 50;
for (const auto& kv : req.params) {
    if (kv.first == "before")       before = kv.second;
    else if (kv.first == "limit") {
        limit = static_cast<std::size_t>(std::strtoull(kv.second.data(), nullptr, 10));
    }
}
if (limit == 0) limit = 50;
if (limit > 500) limit = 500;

auto msgs = store->GetPaginatedMessages(id, before, limit);
std::size_t total = store->GetChatMessagesCount(id);
std::size_t loaded = msgs.size();
nlohmann::json out = {
    {"id", chat->id}, {"title", chat->title},
    {"created_at", chat->created_at}, {"updated_at", chat->updated_at},
    {"total", total}, {"limit", limit},
    {"loaded", loaded},
    {"has_more", loaded < limit},
    {"before", before},
    {"messages", msgArr}
};
```

#### `DELETE /api/chats/:id`

Удаление чата:
```cpp
std::string id = req.matches[1];
bool ok = store->Delete(id);
res.status = ok ? 200 : 404;
```

### Error handler

```cpp
m_server->set_error_handler([](const httplib::Request& req, httplib::Response& res) {
    if (res.status != 404) return;
    if (req.path.starts_with("/api")) {
        nlohmann::json j = {{"error", "not_found"}, {"path", req.path}};
        res.set_content(j.dump(...), "application/json");
    } else {
        res.set_content("404 Not Found: " + req.path + "\n", "text/plain");
    }
});
```

### `Shutdown()`

```cpp
if (m_server) m_server->stop();
if (m_thread.joinable()) m_thread.join();
m_server.reset();
```

---

## Особенности

- **Отдельный поток:** `jthread` с `listen_after_bind()` — сервер не блокирует тик-цикл.
- **Mount:** `/` → `web/`, `/uploads` → `data/chats/uploads`.
- **Config в хендлерах:** `m_cfg` — захваченный реф конфига (живёт всю жизнь).
- **Валидация config:** `Has` перед `Set` — не засорять дерево случайными значениями.
- **Pagination:** `before`/`limit` для бесконечной прокрутки истории.
- **Crash-safety:** `WorkingDirectory` берётся через `m_systems->WorkingDir()` (реф-член).

---

## Связанные классы

| Класс | Роль |
|-------|------|
| `Core::System` | базовый класс. |
| `Core::SystemManager` | `m_systems->WorkingDir()` — смена CWD из UI. |
| `Core::Config` | `m_cfg` — чтение/запись настроек из UI. |
| `Systems::ChatStore` | CRUD чатов через API. |
| `httplib::Server` | HTTP-сервер (cpp-httplib). |
| `WorkingDirectory` | смена рабочей директории. |
