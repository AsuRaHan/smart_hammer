## rag.md

# RAG: как пользоваться

Модуль: `src/Rag/RagSystem.{h,cpp}`.

## 1. Что система делает и чего не делает

**Делает:** хранит чанки текста с эмбеддингами в RAM, ищет по ним гибридно (HNSW-cosine + keyword) и возвращает топ-K фрагментов с метаданными.

**Не делает:**
- Не генерирует ответы (это retrieval, не LLM-чат).
- Не хранит индекс на диск автоматически — только через явный `save_index()`.
- Не строит HNSW при загрузке, если отсутствует `hnsw.bin` (до фикса №2).
- Не использует `hnsw.M`, `hnsw.ef_construction`, `hnsw.ef_search` из конфига нигде, кроме `init_hnsw`.

## 2. Обязательные условия запуска

1. `cfg.enabled = true`.
2. `cfg.index.sources.include_ext` — **непустой**. По умолчанию он пуст, и `index_directory()` проигнорирует все файлы. Пример:
   ```cpp
   cfg.index.sources.include_ext = {".cpp", ".h", ".hpp", ".md", ".txt"};
   ```
3. Embedder доступен по `embedder.base_url` (Ollama, OpenAI-compatible сервер, LM Studio — любой, кто умеет `POST /v1/embeddings` с телом `{"model": "...", "input": "..."}`).
4. `hnswlib/hnswlib.h` подключён в `RagSystem.h` **на верхнем уровне**, вне `namespace SHam` (иначе ошибка `SHam::hnswlib` из предыдущего шага).

## 3. Минимальный рабочий пример

```cpp
#include "Rag/RagSystem.h"

using namespace SHam;

int main() {
    RagSystem::RagConfig cfg;
    cfg.enabled = true;

    cfg.embedder.mode     = RagSystem::EmbedderMode::kRemote;
    cfg.embedder.base_url = "http://127.0.0.1:11434/v1";  // Ollama
    cfg.embedder.model    = "nomic-embed-text";
    cfg.embedder.timeout_sec = 30;

    cfg.index.dir = "data/rag";
    cfg.index.top_k = 4;
    cfg.index.chunking = { .chunk_size = 800, .chunk_overlap = 100, .min_chunk_size = 80 };
    cfg.index.hybrid = { .enabled = true, .keyword_weight = 0.15 };
    cfg.index.hnsw = { .M = 16, .ef_construction = 200, .ef_search = 64 };
    cfg.index.sources.include_ext = {".cpp", ".h", ".hpp", ".md"};
    cfg.index.sources.exclude_globs = {};          // матчится по имени файла, не по пути
    cfg.index.sources.max_file_bytes = 1 << 20;

    RagSystem rag(cfg);
    if (!rag.enabled()) return 1;

    // Индексация директории (обходит рекурсивно, читает файлы с фильтром).
    auto stats = rag.index_directory("src");
    spdlog::info("indexed {} files, {} chunks", stats.file_count, stats.chunk_count);

    // Поиск.
    auto hits = rag.search("как работает index_directory", 5, /*with_meta=*/true);
    for (const auto& h : hits) {
        spdlog::info("[{:.3f}] {}:{}-{} | {}", h.score,
                     h.filename, h.line_start, h.line_end,
                     h.chunk_text.substr(0, 120));
    }

    // Сохранить индекс (иначе потеряется при выходе).
    rag.save_index();
    return 0;
}
```

## 4. Индексация

### 4.1 `index_directory(root)`

- Рекурсивно обходит `root`.
- Фильтрует по `include_ext`, `include_globs`, `exclude_globs`.
- **Glob'ы матчатся по `filename()`, а не по относительному пути.** То есть `"build/**"` не сработает — используйте `"*.tmp"`, `"secret.h"` и т.п.
- Читает файл до `max_file_bytes`.
- Возвращает `CorpusStats{file_count, chunk_count, byte_count}`.
- Внутри вызывает `add_document()` на каждый файл (то есть лок на каждый файл, а не на всю операцию).

### 4.2 `add_document(filename, content)`

- `filename` нужен для выбора грамматики: `.c/.h/.cpp/.cc/.cxx/.hpp/.hxx` → tree-sitter-cpp; `.md` → tree-sitter-markdown; иначе fallback по строкам.
- Возвращает `DocumentId` (начинается с 1) или `0` при ошибке. При ошибке id **сгорает** — счётчик уже увеличен.
- Разбивает на блоки tree-sitter'ом, склеивает их `\n`, затем режет на чанки по `chunk_size` с `chunk_overlap`.
- Эмбеддинг каждого чанка нормализуется по L2 и добавляется в HNSW (label = глобальный индекс чанка в `chunks_`).
- `line_start`/`line_end` — **эвристика**: ищется 64-символьный префикс чанка в склеенном тексте. При повторяющихся фрагментах может врать.

### 4.3 Порядок сохранения

```cpp
rag.index_directory("src");
rag.save_index();   // <-- обязательно
```

`save_index()` пишет:
- `data/rag/chunks.json` — тексты и эмбеддинги (не JSON, а `\x1f`/`\x1e`-разделённый формат, имя вводит в заблуждение);
- `data/rag/keywords.json` — keyword-индекс (при загрузке игнорируется, пересобирается из `chunks.json`);
- `data/rag/hnsw.bin` — бинарь hnswlib.

При следующем запуске конструктор вызывает `load_index()` — читает `chunks.json`, пересобирает `keyword_docs_`, загружает `hnsw.bin` (после фикса №2 — или перестраивает HNSW).

## 5. Поиск

```cpp
auto hits = rag.search(query, top_k, with_meta);
```

- `top_k <= 0` → берётся `cfg.index.top_k`, затем 10.
- Векторная часть:
  - есть HNSW → `searchKnn(q_emb, max(top_k*4, 64))`, similarity = `1 - distance`;
  - нет HNSW → линейный перебор с косинусом.
- Keyword-часть (если `hybrid.enabled`): для каждого токена запроса (длина ≥ 2, не стоп-слово) — если `document_id` чанка встречается в `keyword_docs_[token]`, `+= count * keyword_weight`.
- Сортировка по `score` — убывание.
- `with_meta=false` оставит `filename`, `line_start`, `line_end` пустыми — экономно, если они не нужны.

**Важно:** `SearchResult::id` — это `document_id`, **не** идентификатор чанка. У нескольких чанков одного документа `id` совпадает. Различайте по `chunk_text`/`filename`.

## 6. Embedder

### 6.1 Remote

`POST {base_url}` с телом `{"model": "...", "input": "<текст>"}` и заголовком `Content-Type: application/json`.

Ответ распознаётся в трёх форматах:
- Ollama: `{"embeddings": [[...]]}` или `{"embedding": [...]}`
- OpenAI: `{"data": [{"embedding": [...]}]}`

Текст обрезается до 512 символов (жёстко в `remote_embed`). `api_key`, если непустой, уходит как `Authorization: Bearer ...`.

### 6.2 Fallback (`kNone` или ошибка сети)

Возвращает `std::vector<float>(384)`, где `v[hash(text) % 384] = 1.0f`. Это **заглушка** — для семантического поиска бесполезна. Используйте только чтобы код не падал оффлайн.

### 6.3 Кэш

`embed_cache_` — `unordered_map<string, vector<float>>` под `mutex_`, ключ = `to_string(fnv1a(text))`. Лимит 1024 записи, при переполнении удаляется произвольный (`erase(begin())`).

## 7. Конфиг — что реально работает

| Поле | Работает | Примечание |
|---|---|---|
| `enabled` | да | `false` → `chunks_` пуст, `load_index` не читает диск. |
| `embedder.mode` | да | `kRemote` / `kNone`. |
| `embedder.base_url/model/api_key/timeout_sec` | да | `batch_size` — **нет**. |
| `index.dir` | да | путь к `data/rag` по умолчанию. |
| `index.top_k` | да | fallback для `search(..., top_k=0)`. |
| `index.hnsw.M/ef_construction/ef_search` | да | используются в `init_hnsw`/`setEf`. |
| `index.chunking.*` | да | `chunk_size`, `chunk_overlap`, `min_chunk_size`. |
| `index.hybrid.enabled/keyword_weight` | да | |
| `index.sources.include_ext` | да | **непустой обязателен.** |
| `index.sources.include_globs/exclude_globs` | да | матчинг по `filename()`, не по пути. |
| `index.sources.max_file_bytes` | да | |

## 8. Известные ограничения

1. `save_index()` не вызывается автоматически — пока не добавите в деструктор, зовите вручную.
2. `std::mutex` вместо `recursive_mutex` → deadlock при `add_document`/`search` (фикс №1).
3. При загрузке без `hnsw.bin` HNSW пуст и `search` возвращает ничего (фикс №2).
4. `line_start/line_end` — приблизительные.
5. `SearchResult::id` — id документа, не чанка.
6. Размерность эмбеддинга фиксируется по первому чанку. Смена модели с другой размерностью → HNSW пересоздаётся с нуля при следующем `add_document`, старые векторы несовместимы.
7. Вход в `remote_embed` обрезается до 512 символов — для длинных чанков семантика теряется.
8. Дедупликация `document_id` в `keyword_docs_[term]` не делается.
9. `build_keyword_index()` — мёртвый код, не вызывается нигде.
10. `hnsw_max_elements_` удваивается при переполнении, но `resizeIndex` не потокобезопасен относительно `searchKnn`; у вас всё под одним мьютексом, так что ок.

## 9. Чек-лист перед запуском

- [ ] `std::recursive_mutex` вместо `std::mutex` (иначе зависнет).
- [ ] `hnswlib.h` подключён в `RagSystem.h` на верхнем уровне.
- [ ] `include_ext` непустой.
- [ ] Embedder-сервис доступен, `model` существует.
- [ ] `save_index()` вызывается после индексации.
- [ ] `~RagSystem()` вызывает `save_index()` (или зовёте вручную).
- [ ] `load_index()` перестраивает HNSW из `chunks_`, если `hnsw.bin` отсутствует.

## 10. Что можно улучшить потом

- Батчинг эмбеддингов (`batch_size` уже в конфиге).
- Инкрементальная переиндексация по хешу содержимого файла.
- Нормальный JSON-формат индекса.
- Отдельный id чанка в `SearchResult`.
- Дедупликация `document_id` в `keyword_docs_`.
- Стемминг/лемматизация в `tokenize`.
- Матчинг glob'ов по относительному пути, а не по имени файла.
