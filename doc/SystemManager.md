# Класс `Core::SystemManager`

Менеджер ECS-систем ядра SHam. Управляет регистрацией, инициализацией, тик-циклом
и остановкой всех систем. Хранит единые ссылки на ядро (`Config`, `EventBus`,
`WorkingDirectory`) и передаёт их каждому `System` через `SystemContext`.

> Порядок регистрации = порядок `Init`/`Tick`. `Shutdown` вызывается в **обратном**
> порядке. При провале `Init` — автоматический откат уже инициализированных систем.

Пространство имён: `Core::`.

---

## Обзор

```
SystemManager(config, events, workingDirectory)
  Add<T>(args...)  → зарегистрировать систему (порядок = порядок Init/Tick)
  Get<T>()         → доступ к системе по типу (nullptr, если нет)
  InitAll()        → Init всех систем в порядке регистрации
  TickAll(dt)      → Tick всех систем
  ShutdownAll()    → Shutdown всех систем в обратном порядке
  Count()          → число зарегистрированных систем
  └─ owns: config, events, workingDir, systems
```

`SystemManager` владеет всеми системами (`unique_ptr`). Он сам по себе некопируемый
и обычно хранится внутри `Application` (`m_systems`).

### Конструктор / деструктор

```cpp
SystemManager(Config& config, EventBus& events, WorkingDirectory& workingDirectory);
~SystemManager();
```

- Принимает ссылки на ядро (хранятся как `Config&`, `EventBus&`, `WorkingDirectory&`).
- Деструктор по умолчанию: освобождает владения системами.

### Методы

| Метод | Назначение |
|-------|------------|
| `template<T, Args...> T& Add(Args&&... args)` | Регистрирует систему `T` (производную `System`). Возвращает ссылку на систему. |
| `template<T> T* Get()` | Доступ к системе по типу через `dynamic_cast`. Возвращает `nullptr`, если не зарегистрирована. |
| `bool InitAll()` | Создаёт `SystemContext` и вызывает `Init` всех систем по порядку. |
| `void TickAll(double dt)` | Вызывает `Tick(dt)` у всех систем. |
| `void ShutdownAll()` | Вызывает `Shutdown` у всех систем в обратном порядке. |
| `std::size_t Count() const` | Число зарегистрированных систем. |
| `WorkingDirectory& WorkingDir()` | Доступ к рабочей директории процесса (не к системе). |

---

## Регистрация систем

### `Add<T>(args...)`

```cpp
template<typename T, typename... Args>
T& Add(Args&&... args)
{
    static_assert(std::is_base_of_v<System, T>, "T must derive from Core::System");
    auto ptr = std::make_unique<T>(std::forward<Args>(args)...);
    T& ref = *ptr;
    m_systems.push_back(std::move(ptr));
    return ref;
}
```

- **`static_assert`** гарантирует, что `T` — производная от `Core::System`.
- Создаёт систему через `unique_ptr`, возвращает на «землю» ссылку `ref`
  (lifetime управляется `unique_ptr` в `m_systems`).
- Может принимать аргументы конструктора (`Add<SHam::RagSystem>(ragCfg)`).
- Порядок добавления = порядок инициализации/тик-а.

### `Get<T>()`

```cpp
template<typename T>
T* Get()
{
    for (auto& s : m_systems) {
        if (auto* p = dynamic_cast<T*>(s.get())) return p;
    }
    return nullptr;
}
```

- Ищет систему по полиморфному типу (`dynamic_cast`).
- Возвращает `nullptr`, если система `T` не зарегистрирована.
- Используется агентами для доступа к другим системам
  (`m_systems->Get<SHam::RagSystem>()`).

---

## Жизненный цикл

### `InitAll()`

Создаёт единый `SystemContext` и вызывает `Init` каждой системы по порядку:

```cpp
SystemContext ctx{ m_config, m_events, *this, m_workingDir };
for (auto& sys : m_systems) {
    if (!sys->Init(ctx)) {
        // Откат: Shutdown для всех, что успели инициализироваться до провала.
        for (auto it = m_systems.rbegin(); it != m_systems.rend(); ++it) {
            if (it->get() == sys.get()) break;
            (*it)->Shutdown();
        }
        return false;
    }
}
return true;
```

**Важно:** `SystemContext` строится **один раз** перед циклом. `ctx.systems == *this`,
поэтому системы могут обращаться к `systems->Get<...>()` во время `Init`.

**Откат:** при провале `Init` у какой-то системы выполняются `Shutdown` у всех предыдущих.

### `TickAll(dt)`

Простой проход по всем системам в порядке регистрации:

```cpp
for (auto& sys : m_systems) {
    sys->Tick(dt);
}
```

### `ShutdownAll()`

`Shutdown` в **обратном** порядке регистрации:

```cpp
for (auto it = m_systems.rbegin(); it != m_systems.rend(); ++it) {
    (*it)->Shutdown();
}
```

Обратный порядок важен: если система B зависила от A, то A должен отключиться последним.

---

## Пример использования

```cpp
Core::SystemManager& sysms = app.Systems();

// Регистрация (порядок важен!).
sysms.Add<SHam::Systems::ChatStore>();
sysms.Add<SHam::Systems::HttpServer>();
sysms.Add<SHam::Systems::AgentSystem>();

// Инициализация.
if (!sysms.InitAll()) { /* провал */ }

// Доступ к системе по типу (в агентах).
auto* rag = sysms.Get<SHam::Rag::RagSystem>();

// Тик-цикл.
sysms.TickAll(dt);

// Остановка.
sysms.ShutdownAll();
```

---

## Внутренние детали

- `m_config` / `m_events` / `m_workingDir` — ссылки на ядро (хранятся всю жизнь).
- `m_systems` — `vector<unique_ptr<System>>`, единственный источник правды о системах.
- `WorkingDir()` возвращает `m_workingDir` — рабочую директорию **процесса**
  (не системы), потому что через `SystemContext` её взять нельзя (ctx — локальная переменная).

---

## Особенности

- **Порядок = детерминизм:** `Init`/`Tick` идут в порядке `Add`, `Shutdown` — в обратном.
- **Откат при провале `Init`:** гарантирует частичную инициализацию — либо всё, либо ничего.
- **Единый контекст:** `SystemContext` строится один раз в `InitAll`, а не на каждый `Init`.
- **Геттеры по типу:** агентам нужен доступ к другим системам (`Get<T>()`).

---

## Связанные классы

| Класс | Роль |
|-------|------|
| `Core::System` | базовый класс систем. |
| `Core::Application` | владеет `SystemManager`, вызывает `InitAll`/`TickAll`/`ShutdownAll`. |
| `Core::Config` | настройки (`ctx.config`). |
| `Core::EventBus` | шина событий (`ctx.events`). |
| `Core::WorkingDirectory` | рабочая директория агента (`ctx.workingDirectory`). |
| `SHam::Systems::*` | конкретные системы (ChatStore, AgentSystem и т.д.). |
