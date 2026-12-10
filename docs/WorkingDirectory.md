# Класс `Core::WorkingDirectory`

Управляет **рабочей директорией процесса** (Windows: `SetCurrentDirectory`). Реализует
идею «двух уровней» директорий: стабильный **«дом»** (папка со `SHam.exe`) и изменяемая
**рабочая директория агента** (CWD).

> Ключевая идея: конфиг, чаты, логи и веб-интерфейс привязаны к «дому» (`exeDir`), поэтому
> они не теряются при смене рабочей директории. А инструменты агента (`read_file`,
> `write_file`, `list_dir` и т.д.) резолвят относительные пути через `std::filesystem::current_path()`,
> поэтому автоматически переключаются на другой проект.

Пространство имён: `Core::`.

---

## Обзор

```
WorkingDirectory
  ExeDir()              → «дом» (папка со SHam.exe)
  CurrentDir()          → текущая рабочая директория процесса
  HomeRelToCurrent()    → путь «дома» относительно CWD
  ApplyFromConfig(home) → применить app.working_directory из конфига
  Set(target, home)     → установить рабочую директорию
  ToUtf8()              → строка текущей рабочей директории (UTF-8)
└─ m_exeDir: «дом» приложения
```

### Два уровня директорий

| Уровень | Обозначение | Что в нём привязано | Изменяем? |
|---------|-------------|--------------------|-----------|
| **«Дом»** | `exeDir` | конфиг, чаты, логи, веб-интерфейс | нет (фиксирован) |
| **Рабочая** | `current_path()` | инструменты агента (read_file, write_file...) | да, в любой момент |

Все пути, хранимые в `WorkingDirectory`, резолвлены относительно `exeDir`, поэтому
конфиг/чаты/лог/веб-интерфейс остаются на месте даже после смены рабочей директории.

### Методы

| Метод | Назначение |
|-------|------------|
| `std::filesystem::path ExeDir() const` | Путь к папке со `SHam.exe`. Определяется один раз относительно CWD запуска и имени exe. |
| `std::filesystem::path CurrentDir() const` | Текущая рабочая директория процесса. |
| `std::filesystem::path HomeRelToCurrent() const` | Путь «дома» относительно CWD. Пусто, если мы находимся в доме. |
| `bool ApplyFromConfig(const path& home) const` | Применяет `app.working_directory` из конфига. Возвращает `true`, если путь применён. |
| `bool Set(const std::string& target, const path& home) const` | Устанавливает рабочую директорию. Возвращает `true`, если успешно. |
| `std::string ToUtf8() const` | Строка текущей рабочей директории (UTF-8). |

---

## Пример использования

```cpp
WorkingDirectory wd;

// «Дом» — папка со SHam.exe.
auto home = wd.ExeDir();
spdlog::info("Home = {}", home.string());

// Применяем working_directory из конфига (если задано).
if (wd.ApplyFromConfig(home)) {
    spdlog::info("CWD = {}", wd.CurrentDir().string());
}

// Установка рабочей директории по относительному пути от «дома».
if (wd.Set("F:/work/myapp", home)) {
    spdlog::info("Работаем в {}", wd.CurrentDir().string());
}

// Возврат к исходной директории.
wd.Set("", home);
```

---

## Внутренние детали

### `ExeDir()`

Возвращает `m_exeDir` — «дом» приложения. Определяется один раз (в `Config::ApplyDefaults`
или при конструировании через `Platform::ExecutableDir()`).

### `CurrentDir()`

`std::filesystem::current_path()` — текущая рабочая директория процесса. Именно её
меняет `Set`.

### `HomeRelToCurrent()`

```cpp
return std::filesystem::absolute(m_exeDir).lexically_relative(
    std::filesystem::current_path());
```

Возвращает, как добраться от CWD к «дому». Пусто, если мы уже в доме.

### `ApplyFromConfig(home)`

Читает `config.json` **относительно «дома»** (`home / "config.json"`, а не CWD),
потому что иначе конфиг мог бы «исчезнуть» при смене рабочей директории.

**Логика:**

1. Если `config.json` не существует — `false`.
2. Читает JSON.
3. Если есть `app.working_directory` (не пустой) — проверяет существование
   `home / wd`, создаёт его (`create_directories`), затем вызывает `Set(wd, home)`.
4. Иначе — `false` (рабочая директория = CWD процесса).

### `Set(target, home)`

**Правило дефолта:** если `target` пуст — оставляет CWD как есть и возвращает `true`.

**Логика:**

1. Резолвит путь относительно «дома» (`home / target`), нормализует (`lexically_normal`).
2. **Защита от выхода за пределы «дома»:** если нормализованный путь содержит `..`
   (выходит за `home`) — предупреждение, `false`.
3. Создаёт директорию (`create_directories`). Если не удалось — ошибка, `false`.
4. Проверяет, что это действительно директория.
5. Меняет CWD процесса: UTF-8 → UTF-16 (`MultiByteToWideChar`), затем `SetCurrentDirectoryW`.
   При ошибке — `FormatMessageW` для получения текста ошибки, `false`.
6. Успех — `true`.

> `Set` — **const**, потому что он меняет CWD **процесса** (глобальное состояние),
> а не состояние объекта.

### `ToUtf8()`

`std::filesystem::path(CurrentDir()).string()` — строковое представление CWD в UTF-8.

---

## Приоритет определения рабочей директории

1. **CLI** (`Application::ParseCommandLine`) — приоритетный: `-wd`, `--working-directory`,
   или positional-папка. Переустанавливает CWD процесса.
2. **Конфиг** (`ApplyFromConfig`) — если `app.working_directory` задан.
3. **CWD процесса** — дефолт (обычно папка с exe = свой проект).

---

## Особенности

- **Безопасность:** `Set` запрещает выход за пределы «дома» (запрещает `..`).
- **UTF-8:** пути в UTF-8, конвертация в UTF-16 для Windows API.
- **CWD — глобальное состояние:** поэтому `Set` — const (меняет не объект, а процесс).
- **Конфиг относительно «дома»:** `config.json` всегда ищется через `exeDir`.

---

## Связанные классы

| Класс | Роль |
|-------|------|
| `Core::Platform` | `ExecutableDir()` — определяет `m_exeDir` («дом»). |
| `Core::Config` | `ApplyFromConfig` читает `app.working_directory` из конфига. |
| `Core::Application` | `ParseCommandLine` устанавливает CWD по CLI; `m_workingDir` — член `Application`. |
| `Core::SystemContext` | `workingDirectory` — ссылка на `WorkingDirectory`, передаваемая системам. |
