# Тест-фикстура LlmEngine: эталон «правда» для ContextBudget / MessageAssembler

**Ветка:** `feature/llm-engine-decomposition` (commit `97703ee`)
**Источник эталона:** `src/Systems/LlmClient.cpp` (`BuildMessages`, строки 238–471, помечена «экспериментальная, не менять»).
**Цель:** зафиксировать эталонное поведение бюджетирования и сборки сообщений. Это «правда»,
против которой проверяются `ContextBudget.cpp` и `MessageAssembler.cpp`.

> ⚠️ **Не компилировать.** Пользователь компилирует сам. Фикстура — эталонные входы/выходы.

---

## 1. Карта переноса `BuildMessages`

| Этап | Строки эталона | Целевая функция | Что переносится 1:1 |
|------|----------------|-----------------|---------------------|
| Шаг 1 | 279–291 | `ComputeStubMask(history, recentFull)` | маска stub tool-результатов |
| Шаг 2 | 297–392 | `ComputeBudget(history, params)` | бюджет, startIdx, откат, hard-cap, оценка токенов |
| Шаг 3 | 398–470 | `AssembleMessages(history, params, budget)` | сборка JSON-массива сообщений |

`BuildMessages` = Шаг1(history, recentFull) → Шаг2(history, params) → Шаг3(history, params, budget).

---

## 2. Константы и вспомогательные (из эталона)

```
kStubMaxChars   = 240
kBytesPerToken  = 3.0
kHardMaxMessages = 80
kMaxRollback    = 20
kRecentToolResultsFull = max(0, recentFull)   // recentFull = params.recentToolResultsFull
```

**`EST_STUB`** (stubbed tool message): `kStubMaxChars / kBytesPerToken + 32 = 240/3 + 32 = 80 + 32 = 112`

**`EST(m, stub)`** — оценка одного сообщения в токенах (целочисленное деление):
```
если m.role == "tool" && stub:  return 112
bytes = |m.content| + |m.reasoning| + (m.hasToolCalls ? m.toolCallsBytes : 0) + 64   // 64 — обвязка JSON
return bytes / 3
```

**`promptBudget`** (для params):
```
maxTokens = params.maxTokens > 0 ? params.maxTokens : 4096
если maxTokens >= params.nCtx:
    promptBudget = (params.nCtx > params.safetyMargin) ? params.nCtx - params.safetyMargin : 1
иначе:
    promptBudget = (params.nCtx > maxTokens + params.safetyMargin)
                   ? params.nCtx - maxTokens - params.safetyMargin
                   : 1
systemAndTools = params.systemPromptBytes + params.toolsSchemaBytes
```

**`ComputeStubMask`** (идём с конца, считая tool-сообщения):
```
для i от history.size()-1 до 0:
    если history[i].role == "tool":
        если toolsSeen >= recentFull: stubMask[i] = true   // СТАРЫЕ (дальше от конца) — stub
        toolsSeen++
```
→ первые `recentFull` tool-результатов **с конца** остаются полными; всё, что старше — stub.
Правило: **stub применяется только к role=="tool"**. user/assistant никогда не stubятся.

**`ComputeBudget`** — loop с конца (startIdx от history.size() до 0):
```
accumulated = 0; startIdx = history.size()
while startIdx > 0:
    m = history[startIdx-1]; cost = EST(m, stubMask[startIdx-1])
    если startIdx < history.size() && (systemAndTools + accumulated + cost) > promptBudget:
        break
    accumulated += cost; --startIdx
// откат до границы user/system (≤ kMaxRollback)
rolled = 0
while startIdx > 0 && history[startIdx].role ∉ {user, system} && rolled < kMaxRollback:
    --startIdx; rolled++
// hard-cap
если history.size() - startIdx > kHardMaxMessages: startIdx = history.size() - kHardMaxMessages
```
**`BudgetResult`** (в этой фикстуре):
- `estimatedTokens` = `systemAndTools + accumulated`  (общая оценка, т.к. systemAndTools доступен через params)
- `stubbedToolResults` = `count(stubMask[startIdx .. end) == true)`

**`AssembleMessages`** — loop с `startIdx` по history.size():
```
для i от startIdx до history.size()-1:
    m = history[i]; stub = stubMask[i]
    если user/system:
        isCurrentTurn = (m.role == "user") && (i+1 == history.size())
        если attachments непусты:
            если isCurrentTurn && vision: content = BuildContent(m.content, currentImages)   // multimodal
            иначе: content = m.content + " [image: имя]" для каждого attachment
        иначе: content = m.content
        push {role, content}
    иначе если assistant:
        msg = {role: assistant, content: m.content.empty() ? null : m.content}
        если m.hasToolCalls: msg.tool_calls = <tool_calls из m>
        push msg
    иначе если tool:
        content = stub ? "[tool result removed to save context: N bytes. Call the tool again if you need this data.]"
                    : m.content
        push {role: tool, tool_call_id: m.toolCallId, content}
    иначе: пропустить
// аварийный: если в собранных сообщениях нет ни одного user
если !hasUserTurn: push {role: user, content: BuildContent(input.text, currentImages)}
```

### ⚠️ Разрыв в абстракции (нужно решить)
`BudgetMessage` хранит `hasToolCalls` + `toolCallsBytes`, но `AssembleMessages` в оригинале
выдаёт `msg.tool_calls = m.toolCalls` (полный JSON-массив). В текущем `.h` для `tool_calls`
содержимого нет поля. **Решение:** добавить в `BudgetMessage` поле `nlohmann::json toolCalls`
(или передавать содержимое отдельно). Для тестов используется канонический `tool_calls` (см. TC4).

---

## 3. Тестовые случаи

Формат входов:
- `history` — список BudgetMessage (индексы 0..N-1).
- `params` — BudgetParams.
- `assembleParams` — AssembleParams (systemPrompt, vision, currentImages).
- `input.text` — текст для аварийного user-тура.

### TC1 — Пустая история (аварийный user-тур)
**history:** `[]`
**params:** `{nCtx:8000, maxTokens:4096, safetyMargin:1000, recentToolResultsFull:6, systemPromptBytes:0, toolsSchemaBytes:0}`
**assembleParams:** `{systemPrompt:"", vision:false, currentImages:[]}`
**input.text:** `"What is 2+2?"`

**Expected BudgetResult:** `{startIndex:0, promptBudget:2904, estimatedTokens:0, stubbedToolResults:0, maxTokensExceedsCtx:false}`
(2904 = 8000 − 4096 − 1000, т.к. maxTokens<ctxSize и 8000 > 5096)

**Expected JSON:**
```json
[
  { "role": "user", "content": "What is 2+2?" }
]
```

---

### TC2 — Простой диалог (всё вмещается)
**history:**
| idx | role | content | reasoning | hasToolCalls |
|-----|------|---------|-----------|--------------|
| 0 | system | "System prompt" (13) | "" | false |
| 1 | user | "Hello" (5) | "" | false |
| 2 | assistant | "Hi!" (3) | "" | false |
| 3 | user | "How are you?" (12) | "" | false |
| 4 | assistant | "I'm doing well, thank you" (25) | "" | false |

**params:** `{nCtx:8000, maxTokens:4096, safetyMargin:1000, recentToolResultsFull:6, systemPromptBytes:13, toolsSchemaBytes:0}`
**assembleParams:** `{systemPrompt:"System prompt", vision:true, currentImages:[]}`

**EST:** [25, 23, 22, 25, 29]
- [0] system: (13+64)/3 = 77/3 = 25
- [1] user: (5+64)/3 = 69/3 = 23
- [2] assistant: (3+64)/3 = 67/3 = 22
- [3] user: (12+64)/3 = 76/3 = 25
- [4] assistant: (25+64)/3 = 89/3 = 29
accumulated = 124; systemAndTools = 13.

**Expected BudgetResult:** `{startIndex:0, promptBudget:2904, estimatedTokens:137, stubbedToolResults:0, maxTokensExceedsCtx:false}`
(137 = 13 + 124; promptBudget=2904; все сообщения проходят)

**Expected JSON:**
```json
[
  { "role": "system", "content": "System prompt" },
  { "role": "user", "content": "Hello" },
  { "role": "assistant", "content": "Hi!" },
  { "role": "user", "content": "How are you?" },
  { "role": "assistant", "content": "I'm doing well, thank you" }
]
```
(индекс 4 — user-тур текущего хода, i+1=5 == history.size())

---

### TC3 — Бюджет обрезает + откат до user
**history:**
| idx | role | content |
|-----|------|---------|
| 0 | system | "System prompt" (13) |
| 1 | user | "A" (1) |
| 2 | assistant | "B" (1) |
| 3 | user | "C" (1) |
| 4 | assistant | "D" (1) |
| 5 | user | "E" (1) |
| 6 | assistant | "F" (1) |

**params:** `{nCtx:100, maxTokens:1000, safetyMargin:50, recentToolResultsFull:6, systemPromptBytes:13, toolsSchemaBytes:0}`
**assembleParams:** `{systemPrompt:"System prompt", vision:true, currentImages:[]}`

EST: [25, 21, 21, 21, 21, 21, 21]
- promptBudget: maxTokens(1000) ≥ ctxSize(100) → nCtx(100) > safety(50) ? 100−50 : 1 = **50**
- loop: si=7→[6]cost21: 13+0+21=34>50? нет, acc=21. si=6→[5]cost21: 13+21+21=55>50? **да → break**. startIdx=6.
- откат: history[6]=assistant ∉ {user,system} → startIdx=5 (rolled=1). history[5]=user → стоп.
- hard-cap: 7−5=2 ≤ 80.

**Expected BudgetResult:** `{startIndex:5, promptBudget:50, estimatedTokens:34, stubbedToolResults:0, maxTokensExceedsCtx:true}`
(34 = 13 + 21; maxTokensExceedsCtx = 1000≥100 → true)

**Expected JSON:**
```json
[
  { "role": "user", "content": "E" },
  { "role": "assistant", "content": "F" }
]
```
(индекс 5 — user-тур, i+1=6 ≠ 7, НЕ текущий; поэтому plain text)

---

### TC4 — Stub старых tool-результатов (recentFull=1)
**history:**
| idx | role | content | reasoning | hasToolCalls | toolCallsBytes |
|-----|------|---------|-----------|--------------|----------------|
| 0 | system | "System prompt" (13) | "" | false | 0 |
| 1 | user | "Use tool" (8) | "" | false | 0 |
| 2 | assistant | "" (0) | "" | true | 85 |
| 3 | tool | "result 1" (9) | "" | false | 0 |
| 4 | assistant | "" (0) | "" | true | 85 |
| 5 | tool | "result 2" (9) | "" | false | 0 |
| 6 | user | "Continue?" (10) | "" | false | 0 |

**params:** `{nCtx:8000, maxTokens:4096, safetyMargin:1000, recentToolResultsFull:1, systemPromptBytes:13, toolsSchemaBytes:0}`
**assembleParams:** `{systemPrompt:"System prompt", vision:true, currentImages:[]}`

**Канонический tool_calls** (dump-size = 85):
```json
[{"id":"call_1","type":"function","function":{"name":"get_weather","arguments":"{}"}}]
```

**ComputeStubMask (recentFull=1):** идём с конца:
- i=6 user, i=5 tool(seen0<1→полный, seen→1), i=4 assistant, i=3 tool(seen1≥1→**stub**), i=2 assistant, i=1 user, i=0 system
- stubMask = `[F,F,F,T,F,F,F]` (stub только у tool-сообщения idx 3)

EST:
- [0] system: (13+64)/3 = 25
- [1] user: (8+64)/3 = 24
- [2] assistant: (0+85+64)/3 = 149/3 = 49
- [3] tool stub: **112**
- [4] assistant: (0+85+64)/3 = 49
- [5] tool (не stub): (9+64)/3 = 24
- [6] user: (10+64)/3 = 24
accumulated = 25+24+49+112+49+24+24 = 307; systemAndTools = 13.

**Expected BudgetResult:** `{startIndex:0, promptBudget:2904, estimatedTokens:320, stubbedToolResults:1, maxTokensExceedsCtx:false}`
(320 = 13 + 307; stubbedToolResults = 1 (idx 3))

**Expected JSON:**
```json
[
  { "role": "system", "content": "System prompt" },
  { "role": "user", "content": "Use tool" },
  { "role": "assistant", "content": null,
    "tool_calls": [{"id":"call_1","type":"function","function":{"name":"get_weather","arguments":"{}"}}] },
  { "role": "tool", "tool_call_id": "call_1",
    "content": "[tool result removed to save context: 9 bytes. Call the tool again if you need this data.]" },
  { "role": "assistant", "content": null,
    "tool_calls": [{"id":"call_1","type":"function","function":{"name":"get_weather","arguments":"{}"}}] },
  { "role": "tool", "tool_call_id": "call_2", "content": "result 2" },
  { "role": "user", "content": "Continue?" }
]
```
(assistant idx 2/4: content=null т.к. пусто + tool_calls; tool idx 3 — заглушка; idx 6 — текущий user-тур)

---

### TC5 — Нет user-тура в истории (аварийный user)
**history:**
| idx | role | content |
|-----|------|---------|
| 0 | system | "System prompt" (13) |
| 1 | assistant | "Hmm" (4) |
| 2 | tool | "result" (6) |

**params:** `{nCtx:8000, maxTokens:4096, safetyMargin:1000, recentToolResultsFull:6, systemPromptBytes:13, toolsSchemaBytes:0}`
**assembleParams:** `{systemPrompt:"System prompt", vision:false, currentImages:[]}`
**input.text:** `"?"`

EST: [25, 22, 23]
- [0] system: (13+64)/3 = 25
- [1] assistant: (4+64)/3 = 68/3 = 22
- [2] tool: (6+64)/3 = 70/3 = 23
accumulated = 70.

**Expected BudgetResult:** `{startIndex:0, promptBudget:2904, estimatedTokens:83, stubbedToolResults:0, maxTokensExceedsCtx:false}`
(83 = 13 + 70)

**Expected JSON:**
```json
[
  { "role": "system", "content": "System prompt" },
  { "role": "assistant", "content": "Hmm" },
  { "role": "tool", "tool_call_id": "call_1", "content": "result" },
  { "role": "user", "content": "?" }
]
```
(аварийный user-тур добавлен в конец, т.к. в собранных сообщениях нет user)

---

### TC6 — Hard-cap по числу сообщений
**history:**
- [0] system "System prompt" (13)
- [1..84] = 84 сообщения, чередуя user "Hi" (2) / assistant "There" (5)
  - users: idx 1,3,...,83 (42 шт.), assistants: idx 2,4,...,84 (42 шт.)

**params:** `{nCtx:8000, maxTokens:4096, safetyMargin:1000, recentToolResultsFull:6, systemPromptBytes:13, toolsSchemaBytes:0}`
**assembleParams:** `{systemPrompt:"System prompt", vision:true, currentImages:[]}`

EST: [0]=25; [1..84]: user (2+64)/3=22, assistant (5+64)/3=23
accumulated = 25 + 42·22 + 42·23 = 25 + 924 + 966 = 1915; systemAndTools = 13.
- Бюджет вмещает всё: на si=1 проверка 13+1890+25=1928 ≤ 2904 → startIdx дойдёт до 0.
- hard-cap: 85 − 0 = 85 > 80 → **startIdx = 85 − 80 = 5**.

**Expected BudgetResult:** `{startIndex:5, promptBudget:2904, estimatedTokens:1928, stubbedToolResults:0, maxTokensExceedsCtx:false}`
(1928 = 13 + 1915)

**Expected JSON:** сообщения `[5..84]` (первые 5 обрезаны).
- [5] user "Hi" — **текущий** user-тур (i+1=85 == 85) → multimodal только если vision+images.
- далее чередование assistant "There" / user "Hi" до [84].

---

### TC7 — Откат с ограничением kMaxRollback=20
История — 23 ассистента (без ни одного user). Бюджет tiny (promptBudget=50).
Loop берёт только последние 2 сообщения, затем откат до границы user/system.
Поскольку в истории нет ни одного user/system, откат должен пройти ровно kMaxRollback=20
шагов и остановиться на startIdx=1 (НЕ дойти до 0) — иначе это было бы багом переполнения.

**history:**
- idx 0..22 = assistant, content="a" (1 byte), reasoning=""
- idx 22 — текущий ход (i+1=23 == history.size())

**params:** `{nCtx:100, maxTokens:1000, safetyMargin:50, recentToolResultsFull:6, systemPromptBytes:0, toolsSchemaBytes:0}`
**assembleParams:** `{systemPrompt:"", vision:false, currentImages:[]}`

EST каждого ассистента = (1+0+0+64)/3 = 65/3 = 21.
- promptBudget: maxTokens(1000) ≥ ctxSize(100) → nCtx(100) > safety(50) ? 100−50 : 1 = **50**
- loop (startIdx от history.size()=23):
  - si=23→[22]cost21: условие startIdx(23)<history.size()(23) — ЛОЖЬ → не break. acc=21, si=22.
  - si=22→[21]cost21: 22<23 ИСТИНА. 0+21+21=42>50? НЕТ. acc=42, si=21.
  - si=21→[20]cost21: 21<23 ИСТИНА. 0+42+21=63>50? **ДА → break**. **startIdx=21**.
- откат (kMaxRollback=20): history[21..] все assistant. 20 шагов: 21→20→…→1, rolled достигает 20 → стоп. **startIdx=1** (cap остановил на 1, не 0).
- hard-cap: 23−1=22 ≤ 80.

**Expected BudgetResult:** `{startIndex:1, promptBudget:50, estimatedTokens:42, stubbedToolResults:0, maxTokensExceedsCtx:true}`
(42 = accumulated; maxTokensExceedsCtx = 1000≥100 → true; cap остановил откат на startIdx=1)

**Expected JSON:** ассистенты `[1..22]` (22 шт., content="a") + аварийный user (в построенных нет user):
```json
[
  { "role": "assistant", "content": "a" },
  { "role": "assistant", "content": "a" },
  ... (22 ассистента, content="a") ...
  { "role": "assistant", "content": "a" },
  { "role": "user", "content": "" }
]
```
(откат остановился на startIdx=1 из-за kMaxRollback=20; user-сообщений в истории нет, поэтому добавлен аварийный user из input.text="")

---

### TC8 — Reasoning в оценке токенов
**history:**
| idx | role | content | reasoning |
|-----|------|---------|-----------|
| 0 | user | "Think about this" (16) | "" |
| 1 | assistant | "" (0) | "Let me compute: 2+2=4" (19) |

**params:** `{nCtx:8000, maxTokens:4096, safetyMargin:1000, recentToolResultsFull:6, systemPromptBytes:0, toolsSchemaBytes:0}`
**assembleParams:** `{systemPrompt:"", vision:true, currentImages:[]}`

EST:
- [0] user: (16+0+64)/3 = 80/3 = 26
- [1] assistant: (0+19+0+64)/3 = 83/3 = 27   ← reasoning учитывается
accumulated = 53.

**Expected BudgetResult:** `{startIndex:0, promptBudget:2904, estimatedTokens:53, stubbedToolResults:0, maxTokensExceedsCtx:false}`

**Expected JSON:**
```json
[
  { "role": "user", "content": "Think about this" },
  { "role": "assistant", "content": null }
]
```
(assistant content=null т.к. content пуст; reasoning НЕ выводится в сообщения)

---

## 4. Матрица покрытия
| Сценарий | TC | Проверяет |
|----------|----|-----------|
| Аварийный user (пустая история) | 1 | аварийный push |
| Все сообщения вмещаются | 2 | startIdx=0, plain text |
| Обрезка по бюджету + откат | 3 | break по budget, rollback до user |
| Stub старых tool-результатов | 4 | ComputeStubMask, заглушка, tool_calls |
| Аварийный user при отсутствии user в истории | 5 | hasUserTurn=false |
| Hard-cap по числу сообщений | 6 | kHardMaxMessages=80 |
| Откат с ограничением kMaxRollback=20 | 7 | break + rollback cap (startIdx=1, не 0) |
| Reasoning в оценке | 8 | reasoning.size() в EST |

## 5. Критерий верности
На одном и том же входе `LlmClient::BuildMessages` и `AssembleMessages`+`ComputeBudget` должны
выдавать **одинаковый** `BudgetResult` и **одинаковый** JSON-запрос. Любое расхождение — баг.
