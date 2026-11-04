# Класс `Core::System`

Базовый класс для всех ECS-систем SHam. Определяет жизненный цикл системы
(`Name` → `Init` → `Tick` → `Shutdown`) и передаёт системе единый контекст
(`SystemContext`).

> Система — независимый модуль логики. Все системы наследуют `System`, регистрируются
> в `SystemManager` и получают доступ к ядру через `SystemContext`. Порядок регистрации
> = порядок `Init`/`Tick`, `Shutdown` — в обратном порядке.

Пространство имён: `Core::`.

---

## Обзор

```
System (abstract)
  Name()        → короткое имя для логов (обязательно)
  Init(ctx)     → инициализация ресурсов (по умолчанию true)
  Tick(dt)      → realtime-логика с фиксированным шагом (по умолчанию пусто)
  Shutdown()    → остановка (по умолчанию пусто)
  └─ SystemContext: config, events, systems, workingDirectory
```

`System` — абстрактный (реализовать `Name`). Конструктор/копирование — по умолчанию
(конструктор защищённый, копирование `= delete`).

### Методы

| Метод | Назначение |
|-------|------------|
| `virtual std::string_view Name() const = 0` | Короткое имя системы для логов. Обязательно. |
| `virtual bool Init(SystemContext&) { return true; }` | Инициализация ресурсов. Возвращает `false` — провал, приложение не стартует. |
| `virtual void Shutdown() {}` | Остановка. Гарантированно вызывается из `SystemManager::ShutdownAll`. |
| `virtual void Tick(double dt) {}` | Realtime-логика с фиксированным шагом. Не-realtime-системы могут игнорировать. |

### `SystemContext`

Структура, передаваемая системе на `Init`:

```cpp
struct SystemContext {
    Config&                 config;                 // настройки приложения
    EventBus&               events;                 // шина событий
    SystemManager&          systems;                // менеджер систем
    WorkingDirectory&       workingDirectory;       // рабочая директория агента
};
```

> Система получает **ссылки** на ядро, а не копии. Хранить эти ссылки в системе — по желанию
> разработчика (обычно через `std::shared_ptr` или уникальный экземпляр в `SystemManager`).

---

## Пример реализации

```cpp
class ChatStore : public Core::System {
public:
    std::string_view Name() const override { return "ChatStore"; }

    bool Init(Core::SystemContext& ctx) override {
        m_config      = &ctx.config;
        m_events      = &ctx.events;
        m_workingDir  = &ctx.workingDirectory;
        return true;
    }

    void Tick(double /*dt*/) override {
        // realtime-логика (если нужна)
    }

    void Shutdown() override {
        // очистка ресурсов
    }

private:
    Core::Config*         m_config   = nullptr;
    Core::EventBus*       m_events   = nullptr;
    Core::WorkingDirectory* m_workingDir = nullptr;
};
```

---

## Жизненный цикл

| Этап | Когда | Кто вызывает |
|------|-------|--------------|
| `Name()` | при запросе | `SystemManager` (для логов) |
| `Init(ctx)` | при регистрации (`Add`) | `SystemManager::InitAll` |
| `Tick(dt)` | каждый тик | `SystemManager::TickAll` |
| `Shutdown()` | при очистке | `SystemManager::ShutdownAll` |

`Init` и `Shutdown` — разово по жизни приложения. `Tick` — каждый тик (`realtime.tick_hz`).

---

## Особенности

- **Realtime-семантика:** `Tick(double dt)` предполагает фиксированный шаг времени.
  Не-realtime-системы (хранение чатов, HTTP-сервер) могут не переопределять `Tick`.
- **Гарантии `SystemManager`:** `InitAll` вызывает `Init` всех систем, `TickAll` — `Tick`,
  `ShutdownAll` — `Shutdown` в **обратном порядке** регистрации.
- **Контекст:** система получает ссылки на `config`, `events`, `systems`, `workingDirectory`.
- **Имя:** обязательно для логов (`spdlog` использует `Name()`).

---

## Связанные классы

| Класс | Роль |
|-------|------|
| `Core::SystemManager` | регистрация, `InitAll`/`TickAll`/`ShutdownAll`. |
| `Core::Config` | настройки приложения (`ctx.config`). |
| `Core::EventBus` | шина событий (`ctx.events`). |
| `Core::WorkingDirectory` | рабочая директория агента (`ctx.workingDirectory`). |
| `SHam::Systems::*` | конкретные системы (ChatStore, HttpServer, AgentSystem и т.д.). |
