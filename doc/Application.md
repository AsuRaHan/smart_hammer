# Класс `Core::Application`

Центральный класс приложения **Smart Hammer (SHam)** — десктопного ИИ-агента на C++20 (Windows).
`Application` — это «главное окно» программы: оно инициализирует подсистемы, запускает
фиксированный тик-цикл и управляет жизненным циклом всего приложения.

> `Application` — единственный «точка входа» в runtime. Все системы (`SHam::Systems::*`)
> регистрируются в `SystemManager`, а сетевые потоки только *публикуют* события через
> `EventBus` (`Emit`); хендлеры выполняются на главном потоке (`Subscribe`/`Dispatch`).

Пространство имён: `Core::`.

---

## Обзор

```
Application
  Init()     → CLI → Config → Log → WorkingDirectory → Systems → InitAll()
  Run()      → фиксированный тик-цикл (60 FPS по умолчанию)
  Shutdown() → очистка подсистем
```

Класс **некопируемый** (`= delete` для копирования и переназначения).
Конструктор принимает аргументы командной строки (`argv + 1`); пустой вектор — запуск
из IDE без аргументов.

### Конструктор / деструктор

```cpp
explicit Application(std::vector<std::string> args = {});
~Application();
```

- `args` — аргументы командной строки (без `argv[0]`).
- Деструктор по умолчанию: освобождает владения (`unique_ptr` на `Config`, `SystemManager`,
  сам `EventBus` и `WorkingDirectory`).

### Основной цикл

| Метод | Назначение |
|-------|------------|
| `bool Init()` | Разовая инициализация (идемпотентна: второй вызов вернёт `true`, ничего не делая). Возвращает `false`, если не удалось загрузить конфиг или `tick_hz <= 0`. |
| `int Run()` | Запускает главный цикл: `Tick(dt)` + `Render()` пока `m_running == true`. Возвращает код выхода. |
| `void Shutdown()` | Останавливает цикл и очищает подсистемы (`ShutdownAll`). |

`Init()` устанавливает флаги `m_initialized = true` и `m_running = true`,
запускает таймер `m_startTime` и начинает отсчёт кадров `m_frameCount`.

### Доступ к подсистемам

Публичные getter-методы дают доступ к инициализированным подсистемам:

```cpp
Config&         GetConfig()    { return *m_config; }
EventBus&       Events()       { return m_events; }
SystemManager&  Systems()      { return *m_systems; }
WorkingDirectory& WorkingDir() { return m_workingDir; }
```

- `GetConfig()` — ссылка на конфиг (уже загруженный, `Load()` выполнена).
- `Events()` — шина событий (`Emit`/`Subscribe`/`Dispatch`).
- `Systems()` — менеджер систем (`InitAll`/`TickAll`/`ShutdownAll`), порядок = порядок регистрации.
- `WorkingDir()` — рабочая директория агента.

---

## Жизненный цикл

### 1. `ParseCommandLine(args)` — разбор аргументов

Определяет рабочую директорию из командной строки. Приоритет: CLI > конфиг > CWD.

**Поддерживаемые формы:**

| Форма | Пример |
|-------|--------|
| Positional (папка без флага) | `sh.exe "D:\work\proj"` |
| Явная опция с встроённым путём | `sh.exe -wd "D:\work\proj"` |
| Явная опция без аргумента (значение следует далее) | `sh.exe -wd "D:\work\proj"` / `sh.exe --working-directory "D:\work\proj"` |

**Логика:**

- Ищет позицию опции `-wd` или `--working-directory=` (встроенный путь).
- Ищет форму `-wd`/`--working-directory` без встраиваемого пути — берёт следующий непустой аргумент.
- Если ещё не найдена опция — любой непустой аргумент считается positional-папкой.
- После нахождения папки цикл прекращает разбор (остальные аргументы игнорируются).
- Путь приводится к UTF-8 и устанавливается через `WorkingDirectory::Set()`,
  с восстановлением исходной директории процесса (`ExeDir`).
- Если директория отклонена — логируется предупреждение, возвращается `false`.

**Возвращает** `true`, если рабочая директория была изменена из-за CLI; `false` — иначе.

### 2. `Init()` — инициализация

Идемпотентна: если `m_initialized` — сразу возвращает `true`.

Последовательность:

1. **CLI** — `ParseCommandLine(m_args)`. При успехе рабочая директория переопределяет CWD.
2. **Config** — путь `config.json` берётся относительно каталога с exe (`ExeDir`),
   а не CWD — чтобы конфиг не «исчезал» при смене рабочей директории.
   Если `Load()` не удался — критическая ошибка, `return false`.
3. **Log level** — `Core::Log::Init(file, level)` из `log.file` и `log.level` (дефолт `info`).
4. **Working directory** — если в конфиге `app.working_directory` пуст, рабочая директория = CWD.
   Иначе применяется из конфига (`WorkingDirectory::ApplyFromConfig`).
5. **Realtime** — `realtime.tick_hz` (дефолт 60) → `kFixedDt = 1/tick_hz`;
   `realtime.max_frame_ms` (дефолт 250) → `kMaxFrameTime = maxFrameMs/1000`.
   Если `tickHz <= 0` — ошибка, `return false`.
6. **Systems** — создаётся `SystemManager` и регистрируются системы в порядке:

   | Порядок | Система | Комментарий |
   |---------|----------|-------------|
   | 1 | `SHam::Systems::ChatStore` | первым — хранение чатов |
   | 2 | `SHam::Systems::HttpServer` | веб-сервер (порт 8090) |
   | 3 | `SHam::Systems::WebSocketServer` | WebSocket (порт 8091, `/ws`) |
   | 4 | `SHam::Systems::AgentSystem` | главный агент; нужен доступ к `RagSystem`/`MemorySystem` |

   > **Примечание.** `RagSystem` и `MemorySystem` регистрируются **условно** (только при
   > `rag.enabled`/`memory.enabled` в конфиге) и должны стоять **до** `AgentSystem`,
   > потому что агенту нужен доступ к ним через `SystemManager`. В исходнике их
   > регистрация закомментирована (legacy-паттерн).

---

## Внутренние детали

### Тик-цикл

- `void Tick(double dt)` — вычисляет `dt` с учётом `kMaxFrameTime` (защита от «провалов»
  при больших задержках), вызывает `Systems()->TickAll()` и `Dispatch` событий.
- `void Render()` — `std::this_thread::sleep_for(kMaxFrameTime)` для поддержания целевого FPS.

`Run()` запускает цикл в бесконечном потоке: пока `m_running`, вызывает `Tick(dt)` + `Render()`
и увеличивает `m_frameCount`. При выходе из цикла (`Shutdown`) устанавливает `m_running = false`
и прерывает поток.

### Константы тика

- `kFixedDt = 1.0/60.0` — фиксированный шаг времени (по умолчанию).
- `kMaxFrameTime = 0.25` — максимальное время кадра в секундах (дефолт 250 мс).

### Состояние

- `m_running` — флаг активного цикла.
- `m_initialized` — флаг инициализации (для идемпотентности `Init`).
- `m_startTime` — момент старта таймера (`steady_clock`).
- `m_frameCount` — счётчик кадров.
- `m_args` — исходные аргументы командной строки.

### Владения (чистые)

- `std::unique_ptr<Config> m_config`
- `EventBus m_events` (член, не unique_ptr)
- `std::unique_ptr<SystemManager> m_systems`
- `WorkingDirectory m_workingDir`

---

## Пример использования

```cpp
#include "Core/Application.h"

int main() {
    // Запуск без аргументов
    Core::Application app;

    if (!app.Init()) {
        spdlog::error("[main] Init failed");
        return 1;
    }

    // Можно получить доступ к подсистемам:
    Core::Config&        cfg    = app.GetConfig();
    Core::EventBus&      events = app.Events();
    Core::SystemManager& sysms  = app.Systems();
    Core::WorkingDirectory wd   = app.WorkingDir();

    return app.Run();   // блокирующий тик-цикл
}
```

Запуск с рабочей директорией:

```bat
SHam.exe -wd "D:\work\proj"
```

или позиционно:

```bat
SHam.exe "D:\work\proj"
```

---

## Связанные классы

| Класс | Роль |
|-------|------|
| `Core::Config` | JSON-конфигурация приложения. |
| `Core::EventBus` | Потокобезопасная шина событий. |
| `Core::SystemManager` | Регистрация и тик-цикл ECS-систем. |
| `Core::WorkingDirectory` | Рабочая директория агента. |
| `Core::Log` | Логирование (spdlog). |
| `SHam::Systems::ChatStore` | Хранение истории чатов. |
| `SHam::Systems::HttpServer` | Веб-сервер (статика). |
| `SHam::Systems::WebSocketServer` | WebSocket-сервер чата. |
| `SHam::Systems::AgentSystem` | Главный ИИ-агент и сборщик инструментов. |
| `SHam::Rag::RagSystem` | RAG-система (условная регистрация). |
| `SHam::Memory::MemorySystem` | Долговременная память (условная регистрация). |
