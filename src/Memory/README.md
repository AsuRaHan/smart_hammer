# Подсистема долговременной памяти (Long-Term Memory)

Полноценная переработка старого класса `LongTermMemory` (оставлен в `src/Rag/` как эталон). Новая система построена по принципам **SOLID**: чёткое разделение ответственности, интерфейсы + реализации, расширяемость без изменения существующего кода.

## Архитектура

Система разделена на независимые слои, каждый со своим интерфейсом:

| Слой | Интерфейс | Реализация | Назначение |
|------|-----------|------------|------------|
| **Фасад** | `IMemory` | `MemoryFacade` | Единая точка входа для всего остального кода |
| **Хранилище** | `IMemoryStorage` | `AppendOnlyStorage` | Сохранение/загрузка заметок, версионирование |
| **Индекс** | `IMemoryIndex` | `HnswIndex` | Векторный поиск (hnswlib) + гибридный поиск по ключевым словам |
| **Связи** | `IMemoryLinker` | `MemoryLinker` | Граф зависимостей между заметками (предшественники/последователи) |
| **Категоризация** | `ICategorizer` | `AutoCategorizer` | Авто-определение категории и тегов по тексту |
| **Жизненный цикл** | `ILifecycleManager` | `MemoryLifecycle` | Статусы (active/completed/archived), удаление, архив |
| **Эмбеддинги** | `IEmbeddingProvider` | `NullEmbeddingProvider`, `RemoteEmbeddingProvider` | Получение векторов текста |

`MemoryFacade` собирает все компоненты вместе и предоставляет простой API.

## Структура заметки (`MemoryEntry`)

```cpp
struct MemoryEntry {
    MemoryId id;                    // уникальный идентификатор
    std::string text;               // текст заметки
    std::string category;           // категория (todo, refactor, hint, bugfix, feature, general)
    std::vector<std::string> tags;  // несколько тегов (например: ["llm-engine", "c++", "bug"])
    std::vector<MemoryId> references;   // связанные заметки
    std::vector<MemoryId> dependencies; // от каких заметок зависит эта
    std::vector<MemoryId> required_by;  // каким заметкам требуется эта
    std::string status;             // active | completed | archived
    std::string priority;           // low | medium | high | critical
    std::string source;             // manual | auto | error | build | commit
    std::string project;            // имя проекта
    std::string branch;             // ветка git
    std::string commit_hash;        // хеш коммита
    std::string file_path;          // путь к связанному файлу
    std::string diff_summary;       // краткое описание изменений (diff)
    Timestamp created_at;           // время создания
    Timestamp updated_at;           // время последнего обновления
    int version;                    // версия заметки (1, 2, 3 ...)
};
```

## Как работает

1. **Сохранение** — `MemoryFacade::save(entry)` записывает заметку в `AppendOnlyStorage`, считает эмбеддинг, добавляет в `HnswIndex`, регистрирует связи в `MemoryLinker`.
2. **Поиск** — `MemoryFacade::recall(query, top_k, category_filter)` ищет по векторам и ключевым словам, объединяет результаты, возвращает отсортированные по релевантности.
3. **Связи** — `MemoryFacade::link(source, target, type)` создаёт связь заметка-A → заметка-B. При `recall` можно посмотреть, от каких заметок зависит результат и от каких требуется.
4. **Категоризация** — `AutoCategorizer` анализирует текст и теги, подбирает категорию по ключевым словам (todo, refactor, hint, bugfix, feature).
5. **Жизненный цикл** — заметки можно помечать как `completed` или `archived`, фильтровать по статусу при поиске.

## Примеры применения

### 1. Инициализация

```cpp
#include "Memory/MemoryFacade.h"

auto memory = std::make_shared<SHam::Memory::MemoryFacade>("data/ltm");
memory->initialize();
```

### 2. Сохранить заметку с тегами и связями

```cpp
SHam::Memory::MemoryEntry entry;
entry.text = "Интеграция LlmEngine в AgentSystem: нужно изменить AgentSystem.h/cpp";
entry.category = "feature";
entry.tags = {"llm-engine", "agent-system", "integration"};
entry.source = "manual";
entry.project = "SmartHam";
entry.branch = "feature/llm-engine-decomposition";
entry.status = "active";
entry.priority = "high";

auto id = memory->save(entry);
```

### 3. Связать заметки (построить граф)

```cpp
// заметка-id_2 зависит от заметки-id_1
memory->link(id_1, id_2, "depends_on");  // id_1 -> id_2 (id_2 требует id_1)
```

### 4. Поиск с фильтром

```cpp
auto results = memory->recall("LlmEngine интеграция", 10, "feature");
// вернёт до 10 активных заметок категории feature, отсортированных по релевантности
```

### 5. Посмотреть зависимости

```cpp
auto deps = memory->get_dependencies(note_id);   // что нужно сделать перед этой заметкой
auto reqs = memory->get_required_by(note_id);    // что зависит от этой заметки
```

### 6. Изменить статус (завершить задачу)

```cpp
memory->set_status(note_id, "completed");
```

### 7. Архивировать старые заметки

```cpp
memory->archive(note_id);  // статус = archived, не показывается в обычном recall
```

### 8. Подключение к старому коду (`LegacyAdapter`)

Если в старом коде используется `LongTermMemory`, можно обернуть новую систему:

```cpp
#include "Memory/LegacyAdapter.h"

auto legacy = std::make_shared<SHam::Memory::LegacyAdapter>(memory);
// теперь legacy ведёт себя как старый LongTermMemory
```

## Каталог исходников

```
src/Memory/
├── README.md                 # этот файл
├── IMemory.h                 # общий интерфейс фасада
├── MemoryEntry.h             # структура заметки
├── MemoryConfig.h            # конфигурация (размеры, пороги, веса)
├── MemoryFacade.h / .cpp     # фасад, собирает всё вместе
├── LegacyAdapter.h / .cpp    # адаптер к старой системе
│
├── IMemoryStorage.h
├── storage/
│   └── AppendOnlyStorage.h / .cpp   # append-only хранение + версии
│
├── IMemoryIndex.h
├── index/
│   └── HnswIndex.h / .cpp   # HNSW векторный поиск + гибридный поиск
│
├── IMemoryLinker.h
├── linker/
│   └── MemoryLinker.h / .cpp  # связи между заметками (граф)
│
├── ICategorizer.h
├── categorizer/
│   └── AutoCategorizer.h / .cpp  # авто-категоризация и теги
│
├── ILifecycleManager.h
├── lifecycle/
│   └── MemoryLifecycle.h / .cpp  # статусы, удаление, архив
│
├── IEmbeddingProvider.h
├── embedding/
│   ├── NullEmbeddingProvider.h    # заглушка (нулевые векторы)
│   └── RemoteEmbeddingProvider.h / .cpp  # удалённый эмбеддинг-сервис
```

## Приоритеты развития (по плану)

| Фаза | Что | Статус |
|------|-----|--------|
| 1 | Внутренние ссылки, теги, статус, фильтр по дате | ✅ Реализовано |
| 2 | Динамический размер заметок, версионность, редактирование | 🔄 Частично (версии в AppendOnlyStorage) |
| 3 | Авто-создание из событий, связь с git (commit, branch, diff), связь с файлами | 📋 Поля есть в `MemoryEntry`, осталось подключение к git |
| 4 | Смарт-поиск, синтез информации, предсказания, визуализация графа | 📋 Планируется |

## Как подключить вместо старого класса

1. Новая система уже подключена в `Application.cpp` через `MemoryFacade`.
2. Старый `src/Rag/LongTermMemory` не тронут — оставить как эталон.
3. Если somewhere в коде всё ещё используется старый класс — оберните через `LegacyAdapter` или замените вызовы на `MemoryFacade`.

## Требования

- C++17 или выше
- `spdlog` (логирование)
- `nlohmann/json` (сериализация)
- `hnswlib` (векторный индекс)
- CMake

Сборка: standard CMake (`cmake --build build --config Release`).