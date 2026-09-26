# Техническое задание: бесконечная прокрутка истории чата (фронтенд)

## 1. Контекст и цель

Сейчас фронтенд рендерит **всю** историю активного чата одним вызовом
`renderMessages(state.activeMessages)` (см. `web/js/main.js`, `web/js/messages.js`).
При большом количестве сообщений это тормозит.

На бэкенде уже реализован cursor-based endpoint:
```
GET /api/chats/:id/messages?before=<ISO-ts>&limit=<n>
```
Он возвращает порцию сообщений **старше** `before` (т.е. старые, «наверх»),
вместе с метаданными для пагинации. Фронтенд должен перейти на него:
загружать историю порциями и подгружать старую историю при прокрутке вверх.

**Цель:** пользователь может листать очень длинную историю, не дожидаясь полной
перерисовки, и не нагружая браузер сразу всем массивом.

---

## 2. API-контракт (уже готов на бэкенде, не менять)

### Вход
- `before` — ISO-8601 timestamp (курсор «до»). Пустой → последние `limit` сообщений.
- `limit` — порция. 50 по умолчанию, кап 500.

### Ответ
```json
{
  "id": "...",
  "title": "...",
  "created_at": "...",
  "updated_at": "...",
  "total": 120,
  "limit": 50,
  "loaded": 50,
  "has_more": true,
  "before": "2025-06-14T12:00:00Z",
  "messages": [ /* те же поля, что и в WS: role, content, reasoning, toolCalls, ... */ ]
}
```

**Важно по форматам путей:** бэкенд сериализует вложения с префиксом `/uploads/`
(функция `MessageToJson` в `src/Systems/ChatJson.h`). При prepend-рендеринге
нужно использовать тот же префикс, иначе картинки/файлы не откроются.

---

## 3. Модель данных (фронтенд)

Добавить в `web/js/store.js` объект состояния пагинации. Пример:
```js
state.pagination = {
    activeChatId: null,
    cursor: null,          // timestamp последнего загруженного сообщения
    loaded: 0,             // сколько сообщений в state.activeMessages
    total: 0,              // из ответа (общее число, может не совпадать)
    has_more: false,       // есть ли ещё старее
    loading: false,        // индикатор подгрузки
    limit: 50,
};
```

`state.activeMessages` — **не трогать**, это общий массив. Он теперь будет
содержать уже-загруженные порции. При prepend-подгрузке новые (старые) сообщения
должны вставляться в начало этого массива.

---

## 4. Что именно нужно изменить

### 4.1. `web/js/utils.js` — функция fetchPaginatedMessages

Добавить функцию:
```js
export async function fetchPaginatedMessages(chatId) {
    const p = state.pagination;
    const params = new URLSearchParams();
    if (p.cursor) params.set('before', p.cursor);
    // limit берём из state.pagination.limit (или 50)

    const res = await api('GET', `/api/chats/${encodeURIComponent(chatId)}/messages`, {
        params,   // или собрать query строку вручную
    });
    if (!res.ok) {
        appendError(`Не удалось загрузить историю: ${res.status}`);
        return;
    }
    const data = await res.json();
    p.total     = data.total ?? p.total;
    p.has_more  = data.has_more ?? false;
    p.loaded    = p.loaded + data.messages.length;  // loaded = count в state.activeMessages
    p.cursor    = data.has_more ? data.before : null;
    p.loading   = false;
}
```

**Важно:**
- `cursor` — это `before` из ответа, то есть timestamp **старейшего** сообщения в
  этой порции. Следующая загрузка будет брать всё, что **старше** этого ts.
- Если `has_more === false`, `cursor` ставим в `null` — больше подгружать нечего.
- Проверять `res.ok` (404 → чат не существует, 500 → ошибка сервера).

### 4.2. `web/js/messages.js` — prepend-рендеринг

`renderMessages` сейчас **полностью пересобирает** DOM из `state.activeMessages`
(строки ~32–100 в `messages.js`). Это нужно разделить:

**(а) `renderMessages(messages)`** — оставить как есть, но использовать для
**полного** пере-рендера только при изменении `loaded <= limit` (то есть когда это
первый/единственный рендер полного набора). Либо оставить как есть, если подгрузка
маленькая.

**(б) Новая функция `prependMessages(newMessages)`** — добавляет *старые*
сообщения в начало DOM и в начало `state.activeMessages`, **без** перерисовки
всего.

Логика prepend:
1. Проверить, что `newMessages.length > 0`.
2. Если `state.activeMessages.length === 0` → просто `renderMessages(newMessages)`
   (первый рендер — делаем полным, как сейчас).
3. Иначе — для каждого сообщения порции:
   - вставить узел в начало `messagesEl` (или допустим, после «загрузчика»-заглушки);
   - в начало `state.activeMessages.unshift(msg)`.
4. Обновить `state.pagination.loaded += newMessages.length`.
5. Если в порции нет сообщений — удалить заглушку «Загрузка…».

**Сохранение вложений:** при prepend нужно клонировать узлы, созданные
`renderMessages`, чтобы не сломать ссылки на вложения. Или просто рендерить
отдельно (см. 4.4).

### 4.3. `web/js/messages.js` — заглушка «Загрузка истории…»

При первой загрузке (если `loaded > limit` или история длиннее порции) показывать
заглушку в виде строки/блока «Загрузка истории…», который:
- появляется после первого рендера, если `has_more` и `loaded < total`;
- скрывается, когда новые порции доходят до заглушки;
- удаляется, если `!has_more` (история полностью загружена).

Реализовать через простой DOM-элемент (span/div с классом `msg-loading`),
который вставляется между последним сообщением и «дном» сообщений.

### 4.4. `web/js/messages.js` — изоляция рендера порции

Чтобы не пересоздавать/ломать узлы вложений при prepend, вынести из `renderMessages`
«чистую» функцию рендера одного сообщения:
```js
export function renderOneMessage(msg) {
    // ... текущая логика создания .msg внутри .messages__inner ...
    return el;  // DOM-узел
}
```
`renderMessages` вызывает её циклом; `prependMessages` вызывает её для новых
сообщений и вставляет узлы в начало.

### 4.5. `web/js/store.js` — инициализация pagination

В `init()` (в `main.js`) и/или в `store.js` добавить:
```js
state.pagination = { activeChatId: null, cursor: null, loaded: 0, total: 0,
                     has_more: false, loading: false, limit: 50 };
```
Или расширить существующий `state` (нужно посмотреть, как он строится в store.js).

### 4.6. `web/js/main.js` — инициализация пагинации при старте

В `init()`:
```js
await loadChatList();
if (state.chats.length === 0) {
    await createChat();
} else {
    await selectChat(state.chats[0].id);
}
// ← после выбора чата:
await initPagination(state.activeChatId);   // загрузка первой порции
```

`selectChat` в `chats.js` сейчас вызывает `renderMessages(state.activeMessages)`.
Нужно убедиться, что после `selectChat` запускается `fetchPaginatedMessages`.

### 4.7. `web/js/main.js` — запуск первой порции

`initPagination(chatId)`:
```js
async function initPagination(chatId) {
    state.pagination = { activeChatId: chatId, cursor: null, loaded: 0,
                         total: 0, has_more: false, loading: false, limit: 50 };
    showPaginationLoader();          // показать «Загрузка истории…»
    await fetchPaginatedMessages(chatId);
    // после первой загрузки — показать/скрыть заглушку в зависимости от has_more
}
```

### 4.8. `web/js/main.js` — триггер подгрузки при прокрутке вверх

Добавить IntersectionObserver на «нижнюю» область сообщений (или слушать
scroll/scrollend):
```js
// после загрузки — повесить observer на sentinel-элемент внизу сообщений
observeScrollForMore();
```

Варианты реализации (выбрать один):

**A. IntersectionObserver на sentinel** (рекомендуется):
- после prepend-подгрузки вставить sentinel-элемент (пустой div с id) сразу
  после последнего сообщения (внизу, до дна).
- observer срабатывает при пересечении → `loadMoreMessages()`.

**B. Scroll + debounce** (проще, но менее точно):
- слушать `messagesEl.addEventListener('scroll', onScroll)`;
- при `scrollTop + clientHeight >= scrollHeight - THRESHOLD` (THRESHOLD ~ 400px)
  → отложить на ~150–300ms (`requestAnimationFrame`/`setTimeout`) и вызвать
  `loadMoreMessages()`.

**C. Scrollend** (Chrome): `messagesEl.addEventListener('scrollend', onScroll)`.

Рекомендую **A** — не срабатывает ложно при прокрутке вниз, работает пассивно.

### 4.9. `web/js/main.js` — loadMoreMessages

```js
async function loadMoreMessages() {
    const p = state.pagination;
    if (p.loading || !p.has_more || !p.cursor) return;
    p.loading = true;
    hidePaginationLoader();
    await fetchPaginatedMessages(p.activeChatId);
    await prependMessagesToDom();   // вставить порцию в начало DOM + array
    // observer сам отработает снова при следующей прокрутке
}
```

### 4.10. `web/js/messages.js` — prependMessagesToDom

```js
export async function prependMessagesToDom() {
    const p = state.pagination;
    const msgs = state.activeMessages;
    // (если используем fetchPaginatedMessages, который уже обновил p.loaded)
    // Вставить новые узлы в начало, сохранив вложения:
    const container = messagesEl.querySelector('.messages__inner');
    const nodes = msgs.map(renderOneMessage);
    // вставка в начало (или после заглушки, если она есть):
    container.insertBefore(nodes[0], container.firstChild);
    nodes.forEach(n => container.appendChild(n));
}
```

**Нюанс:** если `renderOneMessage` создаёт узлы заново, то `state.activeMessages`
уже содержит их (fetchPaginatedMessages сделал unshift), и DOM будет в sync.
Если же DOM создаётся отдельно — нужно синхронизировать оба.

### 4.11. Синхронизация state.activeMessages и DOM

Это самый важный пункт. Есть два подхода:

**Подход 1 (рекомендуется): state — источник истины.**
- `state.activeMessages` всегда содержит ВСЁ загруженное.
- При prepend: `state.activeMessages.unshift(...newMessages)`, а DOM —
  `container.insertBefore(nodes, container.firstChild)`.
- `renderMessages` используется только при полной перезагрузке чата
  (смена активного чата) — там тоже `state.activeMessages = payload.messages`.

**Подход 2: DOM — источник истины, state — кэш.**
- Сложнее, больше риска рассинхрона. Не рекомендуем.

---

## 5. Поведение при смене активного чата

- При `selectChat` → `renderMessages(state.activeMessages)` (полный рендер,
  как сейчас).
- Сбросить `state.pagination` под новый чат (activeChatId, loaded=0, cursor=null).
- Запустить `initPagination(newChatId)` — первая порция.
- **Важно:** не потерять `btn-scroll-bottom` / sticky-состояние при полной
  перерисовке (см. 4.12).

---

## 6. Поведение при WS-событиях (assistant_delta / assistant / tool_call)

Сейчас `ws.js` вызывает `appendUserMessage`, `appendContentDelta`,
`finalizeAssistantTurn`, `addToolCall`, `completeToolCall` — они работают с
`state.activeMessages` и DOM. При пагинации:

- **Живой ход** всегда идёт в конец (новые сообщения = последние). Это совместимо
  с пагинацией: prepend-подгрузка старых сообщений не затрагивает «живой» хвост.
- `renderMessages` (полный) сейчас пересоздаёт всё, включая хвост — это ок, потому
  что хвост маленький.
- **Не** нужно менять логику WS-обработчиков. Они добавляют в конец.
- **Крайний случай:** если пользователь пролистал историю, а потом пришёл новый
  ответ — `appendContentDelta` добавляет в конец, что корректно.

Проверить: не ломается ли `finalizeAssistantTurn` при большом `loaded`
(он может пересчитывать индексы/слайды).

---

## 7. UI/UX требования

1. **Загрузчик:** при подгрузке старых порций показывать «Загрузка истории…»,
   затем скрывать. Не показывать, если `has_more === false`.
2. **Блокировка:** во время `p.loading === true` не запускать параллельные
   `loadMoreMessages` (guard в 4.9).
3. **Scroll-to-bottom (sticky):** не ломать текущее поведение «прилипания» к низу.
   После prepend-подгрузки скролл должен остаться на месте (или плавно вернуться
   к низу, если пользователь пролистал вниз).
4. **Ошибки:** если `fetchPaginatedMessages` вернёт 404/500 — показать `appendError`
   и не показывать заглушку.
5. **Пустой чат:** если история пуста — ничего не рендерить, заглушку не показывать.
6. **Кнопка «Ещё» (опционально):** можно добавить текстовую кнопку/подсказку
   «Загрузка истории…» вместо sentinel-observer, но observer предпочтительнее.

---

## 8. Порядок реализации (пошагово)

1. **store.js** — добавить `state.pagination` + расширить `state` (если нужно).
2. **utils.js** — `fetchPaginatedMessages(chatId)`.
3. **messages.js** — вынести `renderOneMessage`; написать `prependMessagesToDom`
   и `prependMessages`; заглушку `show/hidePaginationLoader`.
4. **main.js** — `initPagination`, `loadMoreMessages`, `observeScrollForMore`;
   вызывать в `init()` после `selectChat`.
5. **chats.js** — убедиться, что `selectChat` запускает `initPagination` и сбрасывает
   `state.pagination`.
6. **store.js** — сброс `pagination` при смене чата.
7. **CSS** — стили для заглушки (`.msg-loading`), адаптив под `.scroll-bottom`.

---

## 9. Точки проверки (тесты)

- [ ] Первая загрузка: показывает последние `limit` сообщений (50).
- [ ] Прокрутка вверх: появляются старые сообщения (prepend), без перерисовки хвоста.
- [ ] Заглушка «Загрузка…» появляется/исчезает корректно.
- [ ] При `has_more === false` подгрузка прекращается.
- [ ] Смена чата: сбрасывается pagination, загружается первая порция.
- [ ] Живой ход (WS) не ломается при большом `loaded`.
- [ ] Вложения (картинки/файлы) открываются после prepend (префикс `/uploads/`).
- [ ] Параллельные `loadMoreMessages` не дублируют порции (guard работает).
- [ ] Scroll-to-bottom sticky-поведение сохранено.
- [ ] Ошибка 404/500 от сервера → `appendError`, без краша.

---

## 10. Риски и подводные камни

- **Рассинхрон state vs DOM** — главная опасность. Выбрать один источник истины
  (state) и строго соблюдать.
- **Префикс путей вложений** — бэкенд использует `/uploads/`; при ручном prepend
  нельзя забыть его.
- **`cursor` vs `total`** — `total` на бэкенде может быть приблизительным
  (считается как `m.size()`); `has_more` — надёжный флаг. Ориентироваться на
  `has_more`, а не на `loaded < total`.
- **`limit` на клиенте** — берётся из `state.pagination.limit` (50), кап 500.
- **`renderMessages` vs `prepend`** — не смешивать: либо полный рендер (смена чата),
  либо prepend (подгрузка).
