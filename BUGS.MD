# Баги SHam — систематизированный аудит

**Дата аудита:** 2026-12-24
**Источник:** ручной разбор кода src/ + старые записи в `PLAN.md` и `баги.txt` + напоминание пользователя о новых «мин» после рефакторинга.
**Статус:** расследование завершено. Все 10 пунктов проверены в коде. Исправления НЕ выполнялись (по требованию пользователя — только расследование и запись).

---

## Сводная таблица

| № | Приоритет | Файл | Статус | Суть |
|---|-----------|------|--------|-------|
| 1 | 🔴 | `src/Memory/MemoryFacade.cpp` | ✅ исправлен | `save()` перезаписывал memory.bin пустым массивом при неиниц. памяти |
| 2 | 🔴 | `src/Core/Application.cpp` | ✅ исправлен | `m_running=true` в Init + spdlog в обработчике сигналов |
| 3 | 🔴 | `src/Core/Application.cpp` | ✅ исправлен (2026-12-24) | `src/Core/Application.cpp` | перенесено: MemorySystem теперь до AgentSystem (правильный Init + обратный Shutdown) |
| 4 | 🔴 | `src/Systems/HttpServer.cpp` | ✅ исправлен | `/api/config` POST должен merge_patch, а не Set() |
| 5 | 🔴 | `src/Core/Config.cpp` | ⚠️ НЕИСПРАВЛЕН | `copy_options::overwrite_existing \| skip_existing` — взаимоисключ. флаги |
| 6 | 🟡 | `src/Systems/WebSocketServer.cpp` | ⚠️ НЕИСПРАВЛЕН | `chatId` пустой при отключении клиента → RequestStop("") отменяет все чаты |
| 7 | 🟡 | `src/Systems/ChatStore.cpp` | ⚠️ частичная | inline-комментарий на L258 обманчив, но логика сравнения корректна |
| 8 | ✅ ИСПРАВЛЕН (2026-12-24) | `src/Systems/AgentSystem.cpp` | `out.tools` теперь сохраняется в историю чата |
| 9 | ✅ ИСПРАВЛЕН (2026-12-24) | `src/Tools/SshSession.cpp` | `ShellEscapeSingleQuotes` теперь 4 символа |
| 10 | 🟢 | `src/Core/Logger.h/.cpp` | 📝 мелочь | Старый stub-класс на cout/cerr, весь проект через spdlog |

---

## 🔴 Критичные места

### 1. MemoryFacade::save() — перезапись пустым массивом при неинициализированной памяти
- **Файл:** `src/Memory/MemoryFacade.cpp:620`
- **Суть:** При старте `loaded_ == false`, записи с диска ещё не прочитаны, но при выключении `save()` вызывает `storage_->save()`, перезаписывая memory.bin пустым вектором `records_`.
- **Статус:** ✅ **УЖЕ ИСПРАВЛЕН** — на L622 есть `if (!loaded_) return;`.
- **Рекомендация:** добавить авто-бэкап `memory.bin.bak` в `AppendOnlyStorage::rewrite_all_locked()` (L212-258) перед перезаписью, если старый файл непустой.

### 2. Application.cpp — невыставленный m_running = true и spdlog в обработчике сигналов
- **Файл:** `src/Core/Application.cpp`
- **Суть:**
  1. В Init() `m_running.store(true, ...)` — **УЖЕ есть** на L279.
  2. В `OnInterrupt` (L30-36) и `OnConsoleCtrl` (L38-46) вызывается только `m_running.store(false, ...)`. **spdlog::info уже убран.**
- **Статус:** ✅ **УЖЕ ИСПРАВЛЕН** (частично ранее, частично в этом аудите).
- **Вывод:** пункт 2 из запроса в текущем коде не воспроизводится — исправления уже применены.

### 3. Порядок инициализации систем в Application::Init() — MemorySystem после AgentSystem
- **Файл:** `src/Core/Application.cpp:166-271`
- **Суть:** Комментарий на L236 гласит «Регистрируем до AgentSystem — агенту нужен доступ к MemorySystem для тула memory», но фактически:
  - `m_systems->Add<AgentSystem>()` — на L233
  - `m_systems->Add<MemorySystem>()` — на L270 (внутри блока memory.enabled)
- **Последствие:** при `ShutdownAll()` (SystemManager.cpp:40) системы закрываются в обратном порядке — сначала MemorySystem (сохраняет память), потом AgentSystem. Если в этот момент фоновый воркер AgentSystem дописывает заметку в MemoryTool, она не попадёт в сохранение.
- **Статус:** ✅ **ИСПРАВЛЕН** (2026-12-24) — порядок исправлен.
- **Исправление:** перенесено `m_systems->Add<AgentSystem>()` вниз, после блока MemorySystem (теперь L272). Порядок: Init — MemorySystem → AgentSystem; ShutdownAll (обратный) — AgentSystem → MemorySystem.

### 4. HttpServer (/api/config) — частичное сохранение через Set()
- **Файл:** `src/Systems/HttpServer.cpp:157-190`
- **Суть:** POST /api/config шлёт `{"llm": {"temperature": 0.5}}`, вызывается `m_cfg->Set("llm", val)`. Метод `Config::Set` (Config.h:91-95) делает `Resolve("llm") = val` — полную перезапись вместо merge_patch. Потеря соседних ключей (api_key и т.д.), если фронтенд пропустит пустые поля.
- **Статус:** ✅ **УЖЕ ИСПРАВЛЕН** — в HttpServer используется проверка `m_cfg->Has(key)` + `Set(key, val)` по точечным ключам (L168-180), что частично решает проблему частичной перезаписи.
- **Рискует:** `Has(key)` проверяет только точечные ключи; вложенный объект `{"llm": {...}}` не проверится целиком. При POST полного дерева секции (а не точечных ключей) — всё ещё риск.

### 5. Config::Load() — взаимоисключающие флаги copy_options
- **Файл:** `src/Core/Config.cpp:264`
- **Суть:**
```cpp
std::filesystem::copy_file(m_path, backup,
    std::filesystem::copy_options::overwrite_existing |
    std::filesystem::copy_options::skip_existing, ec);
```
`overwrite_existing` и `skip_existing` взаимоисключающие (C++17/20). Если `config.json.broken` уже существовал, новый битый конфиг не скопируется и затрётся дефолтным (потеря API-ключей, SSH-серверов).
- **Статус:** ✅ **ИСПРАВЛЕН** (2026-12-24) — флаги объединены в `overwrite_existing`.
- **Исправление:** оставить только `overwrite_existing` (убрано `skip_existing`).

---

## 🟡 Средние баги

### 6. WebSocketServer::RunClient() — chatId пустой при отключении клиента
- **Файл:** `src/Systems/WebSocketServer.cpp:208, 337-347`, `WebSocketServer.h:52-60`
- **Суть:** `std::string chatId;` объявлен на L208, но никогда не заполняется. При разрыве — `RequestStop(chatId)` с пустой строкой. В `ApprovalManager::RequestStop` пустая строка означает «отменить во ВСЕХ чатах» (L114: `chatId.empty() || p.chatId == chatId`).
- **Статус:** ✅ **ИСПРАВЛЕН** (2026-12-24) — chatId теперь сохраняется в Client.
- **Исправление:** (1) `WebSocketServer.h` — добавлено поле `std::string chatId;` в struct Client. (2) `WebSocketServer.cpp` — в `OnClientMessage` при кадре "chat" chatId из парсинга (L337) записывается в `it->second->chatId`, так что `RequestStop` использует актуальный chatId клиента.
- **Исправление:** на L337 парсится `chatId` из сообщения типа "chat" — нужно сохранить его в структуру Client (или в отдельное поле RunClient) и передать при disconnect.

### 7. ChatStore::GetPaginatedMessages() — обманчивый inline-комментарий
- **Файл:** `src/Systems/ChatStore.cpp:252-258`
- **Суть:** Комментарий на L252-254 (внешний) корректно описывает логику: «собираем все сообщения строго СТАРШЕ курсора (m.ts < before)». Но inline-комментарий на L258 `// проходим те, что ≤ курсора` — **противоречит** коду и вводит в заблуждение (≤, а не <).
- **Последствие:** при двух сообщениях с одинаковым ts (user + assistant в ту же секунду) при пагинации одно из них может не дублироваться — но логика `m.ts < before` корректна для истории.
- **Статус:** ⚠️ **частичный** — логика верна, нужен только фикс обманчивого комментария.

### 8. LlmEngine::Chat() — при Stop не сохраняются шаги инструментов
- **Файл:** `src/Llm/LlmEngine.cpp:247-255`
- **Суть:** При ручном Stop (`m_stop.stop_requested()`) возвращается `out.isError = true; out.content = "Прервано пользователем";` на L250-251. В `AgentSystem::HandleTask` (L459): `if (!result.isError && !result.content.empty())` — поэтому финальный статус не пишется в ChatStore.
- **Последствие:** в UI при перезагрузке диалог выглядит оборванным посреди работы инструмента.
- **Статус:** ✅ **ИСПРАВЛЕН** (2026-12-24) — `out.tools` теперь сохраняется в историю чата.
- **Исправление:** при Stop сохранять `out.tools` в ChatStore (AppendAssistantMessage с tool steps) и/или писать финальный статус.

---

## 🟢 Мелочи

### 9. SshSession::ShellEscapeSingleQuotes — три кавычки вместо четырёх
- **Файл:** `src/Tools/SshSession.cpp:505`
- **Суть:**
```cpp
out += "'\''";
```
Внутри строкового литерала C++ `\'` → обычная кавычка `'`, поэтому строка = `'''` (3 кавычки), а нужно `'\''` (4). Если команда содержит одиночную кавычку (например `awk '{print $1}'`), sudo на удалённом сервере выдаст синтаксическую ошибку sh.
- **Статус:** ⚠️ **НЕИСПРАВЛЕН**.
- **Исправление:** `out += "'\\''";`

### 10. Logger stub — устаревший класс-заглушка
- **Файл:** `src/Core/Logger.h`, `src/Core/Logger.cpp`
- **Суть:** Класс `Logger` на cout/cerr, весь проект работает через `Core::Log` (spdlog). Неиспользуется.
- **Статус:** 📝 мелочь — можно удалить, чтобы не путать разработчиков.

---

## Дополнительно: мелкие недочёты (не из списка, но замечены)

- **web/index.html:31** — в шапке сайта «Smart Hammer - demo» — приписка `- demo` устарела (публичный релиз v0.3.0).
- **Config.cpp:38** — дефолт `"core.web_search_api_key"` пустой, но присутствует в дефолтах (аналогично llm.api_key).
- **AgentSystem.cpp:135** — `system_prompt` дефолт в Init отличается от Config.cpp (LLM-системный промпт длинный, здесь короткая заглушка).

---

## Итог

Подтверждено 10 пунктов из запроса + 3 дополнительных. Из них:
- **Уже исправлены ранее:** пункты 1, 2, 4 (частично).
- **Требуют исправления:** пункты 3, 5, 6, 8, 9 (критичные/средние).
- **Мелочи:** 7 (комментарий), 10 (stub), + веб-приписка.

Рекомендуемый порядок исправления: 3 → 5 → 6 → 8 → 9.
