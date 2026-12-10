# Модуль `Core::Platform`

Помощник для определения **платформы** под Windows (с фолбэками на macOS/Linux).
Определяет абсолютный путь к текущему исполняемому файлу (`ExecutablePath`) и
папку, в которой лежит `exe` (`ExecutableDir`).

> Используется `Config` для вычисления `Home` (папка со `SHam.exe`) и `Application`
> для определения рабочей директории по CLI.

Пространство имён: `Core::Platform`.

---

## Обзор

```
Core::Platform::ExecutablePath()  → абсолютный путь к exe (std::filesystem::path)
Core::Platform::ExecutableDir()   → папка с exe (parent_path, lexically_normal)
└─ _WIN32: GetModuleFileNameW (растущий буфер)
    __APPLE__: _NSGetExecutablePath
    else: /proc/self/exe (Linux/Unix)
```

### Функции

| Функция | Назначение |
|---------|------------|
| `std::filesystem::path ExecutablePath()` | Абсолютный путь к текущему исполняемому файлу. Пусто, если ОС не дала его узнать. |
| `std::filesystem::path ExecutableDir()` | Папка, в которой лежит `exe`. Если путь получить не удалось — текущая рабочая директория (`current_path`). |

---

## Реализация по платформам

### Windows (`_WIN32`)

`GetModuleFileNameW(nullptr, buf, size)` — получает путь к exe в `wchar_t`-буфер.

**Проблема:** `MAX_PATH` (260) мал для путей с префиксом `\\?\`. Поэтому буфер
**динамически растёт** (удваивается) до тех пор, пока не вместит путь или не упрётся
в лимит ОС (32767 символов).

### macOS (`__APPLE__`)

`_NSGetExecutablePath` — сначала узнаём нужный размер, потом читаем.
Путь может содержать симлинки → канонизируем мягко (`weakly_canonical`), чтобы
не падать, если что-то не резолвится.

### Linux / Unix (else)

`/proc/self/exe` — симлинк на бинарь. Фолбэк: прямой `readlink`, если `/proc`
не смонтирован (например, контейнер без procfs).

---

## Внутренние детали

### `ExecutablePath()`

- Возвращает пустой путь, если `GetModuleFileNameW` вернул 0 (ошибка).
- Возвращает пустой путь, если упрёлся в лимит ОС (32768+ символов).

### `ExecutableDir()`

```cpp
const auto p = ExecutablePath();
if (p.empty()) return std::filesystem::current_path();   // фолбэк
return p.parent_path().lexically_normal();               // папка с exe, нормализованная
```

`lexically_normal()` — убирает `..`/`.` из пути.

---

## Пример использования

```cpp
auto home = Core::Platform::ExecutableDir();   // папка со SHam.exe
auto exe  = Core::Platform::ExecutablePath();  // полный путь к SHam.exe
```

---

## Связанные классы / зависимости

| Класс | Роль |
|-------|------|
| `Core::Config` | `m_home = Platform::ExecutableDir()` — база для конфига/чатов/логов. |
| `Core::Application` | `ParseCommandLine` восстанавливает CWD через `ExeDir()`. |
| `std::filesystem` | пути и нормализация. |
