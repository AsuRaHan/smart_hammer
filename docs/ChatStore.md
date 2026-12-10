# Класс `SHam::Systems::ChatStore`

**Первая зарегистрированная ECS-система** — потокобезопасное хранилище чатов. Пишет
per-chat JSON в `data/chats/`, а вложения (картинки из UI) — как текст data-URL в
`data/chats/uploads/<chatId>/<id>.txt`.

> Регистрация — **первой** в `Application::Init`, потому что `AgentSystem` и `LlmEngine`
> нуждаются в `ChatStore` (доступ к историям и bytes картинок).

Пространство имён: `SHam::Systems`.

---

## Обзор

```
ChatStore (final : System)
  Init(ctx)              → dir = storage.chats_dir → create_directories → LoadFromDisk
  Shutdown()             → пусто (ничего не нужно чистить)
  Create(title)          → новый чат (id + title + created_at)
  Delete(id)             → удалить чат с диска
  Get(id)                → ChatData (если есть)
  List()                 → ChatSummary[], отсортировано по updated_at (новые сверху)
  GetChatMessagesCount(id)
  GetPaginatedMessages(id, before, limit)  → cursor-based pagination
  AppendMessage(chatId, role, content, attachments)
  AppendAssistantMessage(chatId, content, reasoning)
  AppendToolExchange(chatId, assistantContent, steps)
  SaveAttachment(chatId, dataUrl)
  DataUrlForPath(path)
  SetTitle(chatId, title)
  AutoTitle(chatId, firstMessage)
└─ m_mtx, m_dir, m_chats (in-memory map)
```

### Роль в архитектуре

`ChatStore` — слой персистентности. `AgentSystem` и `LlmEngine` обращаются к нему:
`Get(chatId)->messages` (история для контекста), `SaveAttachment` (картинки из UI),
`AutoTitle`, `GetPaginatedMessages` (бесконечная прокрутка в UI).

---

## Методы

| Метод | Назначение |
|-------|------------|
| `bool Init(Core::SystemContext& ctx)` | `dir = config["storage.chats_dir"]` → создаёт папку → `LoadFromDisk()`. |
| `void Shutdown()` | Пусто. |
| `std::string Create(const std::string& title = "Новый чат")` | Создаёт чат, сохраняет на диск, возвращает id. |
| `bool Delete(const std::string& id)` | Удаляет чат с диска и из памяти. |
| `std::optional<ChatData> Get(const std::string& id) const` | Читает чат из памяти. |
| `std::vector<ChatSummary> List() const` | Список чатов, отсортирован по `updated_at` (новые сверху). |
| `std::size_t GetChatMessagesCount(const std::string& id) const` | Число сообщений в чате. |
| `std::vector<const StoredMessage*> GetPaginatedMessages(id, before, limit) const` | Cursor-based pagination (для бесконечной прокрутки). |
| `bool AppendMessage(chatId, role, content, attachments = {})` | Добавляет сообщение (user/assistant/tool/system). |
| `bool AppendAssistantMessage(chatId, content, reasoning = "")` | Финальное assistant-сообщение turn'а. |
| `bool AppendToolExchange(chatId, assistantContent, steps)` | Сохраняет обмен инструментом одним блоком. |
| `std::string SaveAttachment(chatId, dataUrl)` | Сохраняет data-URL картинки как текст. Возвращает rel-path. |
| `std::string DataUrlForPath(path)` | Читает сохранённый data-URL по rel-path. Возвращает строку. |
| `bool SetTitle(chatId, title)` | Меняет заголовок чата. |
| `bool AutoTitle(chatId, firstMessage)` | Ставит авто-заголовок из первого сообщения. |

---

## Структуры данных

| Структура | Поля | Назначение |
|-----------|------|------------|
| `StoredToolStep` | `callId`, `name`, `arguments`, `result` | Шаг выполнения инструмента (вызов модели + результат). |
| `StoredMessage` | `role`, `content`, `ts`, `attachments`, `reasoning`, `toolCallId`, `toolCalls`, `tools` | Одно сообщение. |
| `ChatData` | `id`, `title`, `created_at`, `updated_at`, `messages` | Данные чата. |
| `ChatSummary` | `id`, `title`, `updated_at`, `message_count` | Краткое описание чата (для списка). |

### `StoredMessage`

| Поле | Тип | Роль |
|------|-----|------|
| `role` | `std::string` | `"user"` \| `"assistant"` \| `"tool"` \| `"system"`. |
| `content` | `std::string` | Содержимое сообщения. |
| `ts` | `std::string` | ISO8601 UTC (фикс-ширинная строка → сравнение как строка = хронология). |
| `attachments` | `vector<std::string>` | Относительные пути вложений: `"<chatId>/<uuid>.txt"`. |
| `reasoning` | `std::string` | Final reasoning (идёт вместе с финальным ответом). |
| `toolCallId` | `std::string` | Для `role=="tool"` — id вызова, на который отвечает результат. |
| `toolCalls` | `json` | Для `role=="assistant"` с tool_calls — массив в формате OpenAI. |
| `tools` | `vector<StoredToolStep>` | Старое поле — для UI-отображения. **НЕ** используется при отправке в модель. |

> `role=="tool"` — это отдельное сообщение-ответ на вызов инструмента. `role=="assistant"`
> с `toolCalls` — это вызовы инструментов (в формате OpenAI).

---

## Внутренние детали

### `Init(ctx)`

```cpp
const auto dirStr = ctx.config.Get<std::string>("storage.chats_dir", "data/chats");
m_dir = std::filesystem::absolute(dirStr).lexically_normal();
std::filesystem::create_directories(m_dir, ec);
if (ec) { /* error */ return false; }
LoadFromDisk();
```

Папка берётся из конфига (`storage.chats_dir`, дефолт `data/chats`), приводится к
абсолютному пути. Создаётся директория, затем `LoadFromDisk()`.

### `LoadFromDisk()`

Полное перечтение с диска при старте (взамен старого in-memory содержимого).
```cpp
std::lock_guard lk(m_mtx);
m_chats.clear();
// если dir не директория — return
for (entry in directory_iterator(m_dir)) {
    if (!regular_file || extension != ".json") continue;
    try {
        ifstream in(entry.path());
        if (!in.is_open()) continue;
        json j; in >> j;
        m_chats[c.id] = ChatFromJson(j, entry.path().stem().string());
    } catch (const std::exception& e) {
        spdlog::warn("[ChatStore] Skip bad file '{}': {}", ..., e.what());
    }
}
```

Повреждённые файлы пропускаются (с предупреждением), не ломают запуск.

### `SaveChatLocked(const ChatData& c)`

Атомарное сохранение на диск:
1. Пишет в `path + ".tmp"` (частичный файл).
2. `rename(tmp, path)` — атомарная подмена (не оставляет полу-записанный JSON).
3. При ошибке — удаляет tmp.

> `_Locked` — потому что вызывается под уже удерживаемым `m_mtx`.

### `GetPaginatedMessages(id, before, limit)`

Cursor-based pagination для бесконечной прокрутки истории.
`before` — ISO8601 timestamp. Возвращает `limit` сообщений **старше** курсора
(более ранних, «наверх»).

```cpp
for (const auto& m : messages) {
    if (out.size() >= limit) break;
    if (!before.empty() && m.ts <= before) continue;  // пропускаем ≤ курсора
    out.push_back(&m);
}
```

**Гарантии:** `ts` — фикс-ширинная строка с UTC → сравнение как строка = хронологическое.
`append-only` → порядок не ломается.

### `AppendToolExchange(...)`

Сохраняет весь обмен одного tool-вызова одним блоком:
1. assistant-сообщение с массивом `tool_calls` (в формате OpenAI).
2. по одному tool-сообщению на каждый вызов с результатом.

Так гарантируется, что assistant/tool всегда идут парой — модель поймёт цепочку.

```cpp
// AppendStoredMessageLocked НЕ берёт m_mtx (вызывается под lock), поэтому держим
// один общий lock на всё время обмена — иначе дедлок.
std::lock_guard lk(m_mtx);

// 1. assistant-сообщение с tool_calls (OpenAI format)
{
    StoredMessage m;
    m.role    = "assistant";
    m.content = assistantContent;    // может быть пустым — это нормально
    m.tools   = steps;               // для UI
    m.toolCalls = nlohmann::json::array();
    for (const auto& s : steps) {
        m.toolCalls.push_back({
            {"id",   s.callId},
            {"type", "function"},
            {"function", {{"name", s.name}, {"arguments", s.arguments}}}});
    }
    if (!AppendStoredMessageLocked(chatId, std::move(m))) return false;
}

// 2. по одному tool-сообщению на каждый вызов
for (const auto& s : steps) {
    StoredMessage m;
    m.role        = "tool";
    m.toolCallId  = s.callId;
    m.content     = s.result;
    if (!AppendStoredMessageLocked(chatId, std::move(m))) return false;
}
```

### `SaveAttachment(chatId, dataUrl)`

```cpp
auto parsed = ChatUtils::ParseDataUrl(dataUrl);
if (!parsed) { /* warn */ return ""; }
auto chatDir = m_dir / "uploads" / chatId;
std::filesystem::create_directories(chatDir, ec);
const std::string id   = ChatUtils::GenerateId("a");
const auto        path = chatDir / (id + ".txt");
// dataUrl (весь текст data-URL) → файл
return chatId + "/" + id + ".txt";
```

Вложения хранятся как **текст** data-URL (включая `data:...`) в `data/chats/uploads/<chatId>/<id>.txt`.
Возвращает относительный путь `"<chatId>/<uuid>.txt"`, который UI mount-ит как `/uploads`.

### `DataUrlForPath(path)`

Читает сохранённый data-URL по rel-path:
1. `IsSafeRelativePath(path)` — отклоняет `..`, абсолютные пути, пустые компоненты.
2. Путь относительно `m_dir / "uploads"`.
3. Проверяет, что это regular-file.
4. Читает содержимое, обрезает `\r\n\t ` по краям (data-URL должен быть одной строкой).

### `AutoTitle(chatId, firstMessage)`

Ставит заголовок из первого сообщения, если он ещё дефолтный (`"Новый чат"`):
```cpp
if (!title.empty() && title != kDefaultTitle) return false;
std::string t = firstMessage;
if (auto nl = t.find('\n'); nl != npos) t.resize(nl);       // до первой строки
if (t.size() > kAutoTitleMaxLen) t = t.substr(0, kAutoTitleMaxLen) + "…";  // ≤ 40 символов
if (t.empty()) t = kDefaultTitle;
title = t;
```

---

## Константы

| Константа | Значение | Назначение |
|-----------|----------|------------|
| `kDefaultTitle` | `"Новый чат"` | Значение по умолчанию для title. |
| `kUploadsSubdir` | `"uploads"` | Подпапка для вложений. |
| `kAutoTitleMaxLen` | `40` | Максимальная длина авто-заголовка. |

---

## Пример использования

```cpp
ChatStore& store = ctx.systems.Get<ChatStore>();

// Создание чата.
auto chatId = store.Create("Мой проект");

// Добавление сообщений.
store.AppendMessage(chatId, "user", "Привет!");
auto res = store.AppendAssistantMessage(chatId, "Привет! Чем помогу?");

// Автотитул из первого сообщения.
store.AutoTitle(chatId, "Привет!");

// Получение истории (для контекста LLM).
auto chat = store.Get(chatId);

// Вложения (картинки из UI).
std::string rel = store.SaveAttachment(chatId, dataUrl);  // "<chatId>/<uuid>.txt"
std::string data = store.DataUrlForPath(rel);

// Бесконечная прокрутка.
auto msgs = store.GetPaginatedMessages(chatId, cursorTs, 20);
```

---

## Особенности

- **Потокобезопасно:** весь доступ к `m_chats` защищён `m_mtx`.
- **Atomic writes:** `.tmp` + `rename` — не оставляет полу-записанный JSON.
- **Crash-safety:** чаты на диске → при перезапуске `LoadFromDisk()` восстанавливает.
- **Безопасность путей:** `IsSafeRelativePath` отклоняет `..`/абсолютные пути.
- **`ts` как строка:** фикс-ширинная ISO8601 UTC → сравнение как строка = хронология.
- **`Shutdown` пуст:** ничего не нужно чистить (всё в `m_mtx` + на диске).

---

## Связанные классы

| Класс | Роль |
|-------|------|
| `Core::System` | базовый класс. |
| `Core::SystemManager` | регистрация (первой в `InitAll`). |
| `SHam::Systems::AgentSystem` | использует `Get`/`SaveAttachment`/`AutoTitle`. |
| `SHam::Llm::LlmEngine` | читает историю/картинки через `SetStore`. |
| `ChatUtils` | helpers: `GenerateId`, `NowIso`, `ParseDataUrl`. |
| `Core::Config` | `storage.chats_dir` — директория чатов. |
