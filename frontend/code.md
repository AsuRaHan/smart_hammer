# Разбор: где агент не прав

Наконец-то есть код. Плохая новость: **главный вопрос (vision) подтверждён — гейта нет, а прикрепление изображений сломано вообще**. Плюс куча рантайм-багов, из-за которых новый фронт не работает даже без vision.

---

## 🔴 1. Прикрепление изображений не работает ВООБЩЕ

### `Composer.vue` — `images` никогда не заполняется
```js
const images = ref([]);
...
function removeImage(i) { images.value.splice(i, 1); }
```
Есть `images` (ref, пуст), есть `removeImage`, есть шаблон отображения `composer__attachments-list`… **но нет ни одного способа заполнить `images`**:

- ❌ нет `<input type="file">`
- ❌ нет кнопки 📎
- ❌ нет drag&drop
- ❌ нет paste handler (`@paste`)
- ❌ нет `addImage` функции

`images` всегда `[]`. При отправке в бэкенд уходит `{ text, images: [] }` — всегда пустой массив. Т.е. даже если бы бэкенд умел обрабатывать картинки, они бы никогда не пришли.

### `MessageInput.vue` — `clear` в шаблоне, но функции нет
```vue
<button class="icon-btn" @click="clear" ...>Очистить</button>
```
```js
return { text, hasContent, submit, stop, handleSendClick, handleKeydown };
```
`clear` **не определён** в `setup()`. Клик → Vue warning `Property "clear" was accessed during render but is not defined` и ничего не происходит. Кнопка «Очистить» не работает.

### `MessageInput.vue` — props есть, но Composer их не передаёт
```js
props: {
  images: { type: Array, default: () => [] },
  addImage: { type: Function, default: null },
  removeImage: { type: Function, default: null },
},
```
А `Composer.vue`:
```vue
<MessageInput :disabled="disabled || sending" @send="submit" @stop="stop" />
```
`images`, `addImage`, `removeImage` **не переданы**. Т.е. у `MessageInput` был задел на attach, но в живом дереве он пустой.

### 🚨 Vision-гейт отсутствует везде
- `stores/config.js` — `const vision = computed(() => llm.value.vision !== false)` ✅ правильно, при твоём `vision: false` даст `false`.
- **Но `vision` ни разу не используется** ни в одном `.vue`. Grep по всему фронту: `vision` встречается только в `config.js` (определение) и в JSDoc-типах `api/types.js`.

В итоге: кнопки attach нет, но и не проверяется «можно ли». Если завтра добавить кнопку без гейта — она будет работать при `vision=false` и отправлять `image_url` в незрячую модель. Это тот самый провал, о котором я писал 3 ответа назад.

---

## 🔴 2. Рантайм-баги — фронт ломается сам по себе

### 2.1. `ApiClient` — `baseUrl` игнорируется из-за приоритета операторов
```js
const url = this.baseUrl + path.startsWith('/') ? path : '/' + path;
```
`+` и `.startsWith` выше `?:`. Это читается как:
```js
(this.baseUrl + path.startsWith('/'))   // '/api' + true → '/apitrue' (truthy)
  ? path
  : '/' + path
```
→ **всегда `path`, `baseUrl` не приклеивается никогда**.

Последствия:
- `api.get('/api/chats')` → `fetch('/api/chats')` ✅ (случайно, потому что путь уже с `/api`)
- `api.get('/config')` (в `stores/config.js`) → `fetch('/config')` ❌ **должно быть `/api/config`**
- `api.get('/working-directory')` (в `stores/config.js`) → `fetch('/working-directory')` ❌
- `api.get('/tools')` (в `ToolPanel.vue`) → `fetch('/tools')` ❌ **должно быть `/api/tools`**

**Config не загрузится, ToolPanel sync не работает, cwd не загрузится.** Правильно:
```js
const url = this.baseUrl + (path.startsWith('/') ? path : '/' + path);
```

### 2.2. `App.vue` — `chatStore.createChat` не существует
```js
async function createChat() {
  await chatStore.createChat();
```
А в `stores/chats.js` есть только `createChatInFolder`, `createChat` нет. Клик «+ Новый чат» в sidebar → **TypeError: chatStore.createChat is not a function**. (В `ChatList.vue` правильно: `createChat: store.createChatInFolder`.)

### 2.3. `App.vue` — `MemoryPanel` и `UsageMeter` не зарегистрированы в `components`
```js
components: { ChatList, Messages, Composer, ToolPanel },
```
А в шаблоне:
```vue
<ToolPanel />
<MemoryPanel />
<UsageMeter />
```
`MemoryPanel` и `UsageMeter` импортированы, но **не в `components`** → Vue выдаст `Failed to resolve component: MemoryPanel` (в production просто отрисует пустые `<memorypanel>` / `<usagemeter>`). Т.е. панель памяти и метрика контекста **не отрисуются**.

### 2.4. `App.vue` — `chatStore.getActiveChat.title` в шаблоне
```vue
{{ chatStore.getActiveChat ? chatStore.getActiveChat.title : 'Чат' }}
```
`getActiveChat` в store — это **функция** (`function getActiveChat() { ... }`), а не значение. `chatStore.getActiveChat` — truthy (это function), поэтому условие всегда true. `chatStore.getActiveChat.title` → `undefined`. В topbar всегда пустой заголовок.

Нужно либо `chatStore.getActiveChat?.().title`, либо переделать на computed в `App.vue`:
```js
const activeChat = computed(() => chatStore.getActiveChat?.());
```

---

## 🟠 3. Логические баги — стриминг и WS не работают

### 3.1. `assistant_delta` создаёт НОВОЕ сообщение, а не обновляет последнее
```js
case 'assistant_delta':
  chatStore.appendMessage(payloadMsg(p.chatId, p));
  break;
```
```js
function appendMessage(msg) {
  activeMessages.value = [...activeMessages.value, msg];
}
```
На каждый дельта-чек приходит новое сообщение с тем же `id = p.id || chatId`. В `Messages.vue` `v-for="m in messages" :key="m.id"` → Vue схлопнет дубликаты по key, но список растёт, и отображается только последний (или все с одинаковым key — неопределённо). **Стриминг ответа ассистента не работает.** Нужен upsert:
```js
function upsertMessage(msg) {
  const idx = activeMessages.value.findIndex(m => m.id === msg.id);
  if (idx >= 0) activeMessages.value[idx] = msg;
  else activeMessages.value.push(msg);
}
```

### 3.2. `chat_list` — case пустой
```js
case 'chat_list': {
  debug('App', 'chat_list', p.chats?.length);
  break;
}
```
Комментарий: «Заменили на полную перезагрузку через store.load()». Но **`chatStore.load()` не вызывается**. Т.е. WS-событие `chat_list` ничего не обновляет.

### 3.3. `chat_history` — берёт `p.text`, игнорирует `p.messages`
```js
case 'chat_history': {
  chatStore.setActiveChatId(p.chatId);
  chatStore.appendMessage(payloadMsg(p.chatId, p));
```
`p` — это полный payload истории. В `payloadMsg` берётся `p.text`, но у истории нет `text` — есть `messages[]`. **Полная история чата не отображается.**

### 3.4. Tool calls игнорируются на 3 уровнях
- `App.vue`:
  ```js
  if (typeof toolsStore.appendToolCall === 'function') { toolsStore.appendToolCall(p); }
  ```
- В `stores/tools.js` функций `appendToolCall`/`appendToolResult` **нет** (есть только `setTools, setEnabled, toggle, getTool`).
- `typeof ... === 'function'` защищает от исключения → **вызов никогда не произойдёт**. Tool events молча теряются.
- `Messages.vue` не имеет шаблона для tool_calls/tool_results (только `content`, `images`, `reasoning`).

**Ты не увидишь, что модель вызвала `memory` или `run_command`.** В `TZ_agent.md` п. 3.3: «Отображение вызовов инструментов в чате» — не выполнено.

### 3.5. `UsageMeter` не обновляется при загрузке
`App.vue` в `onMounted` вызывает `configStore.load()` и `chatStore.load()`, но **`usageStore.load()` не вызывается**. Метрика появится только после первого WS-события `usage`. Учитывая 3.4 (WS `usage` — может не приходить от бэкенда), панель может остаться пустой вообще.

### 3.6. `useWebSocket` — `configStore.getWsUrl` не существует
```js
if (wsConfig?.getWsUrl) { currentUrl = wsConfig.getWsUrl(); return currentUrl; }
```
В `stores/config.js` есть `wsUrl` (computed) и `resolveWsUrl`, но **не метод `getWsUrl`**. Условие всегда false → падает на `ws://${window.location.hostname}:8091/ws`. **Порт из `config.ws.port` не учитывается.** Если у тебя в конфиге что-то поменялось — WS не подключится.

### 3.7. `useApiClient` — `configStore.getApiBaseUrl` не существует
```js
const baseUrl = opts.baseUrl ?? (opts.configStore?.getApiBaseUrl?.() ?? '/api');
```
В `stores/config.js` такого метода нет. `opts.configStore?.getApiBaseUrl?.()` = `undefined` → `'/api'`. Работает как fallback, но `frontend.api_base_url` из `config.json` **игнорируется**.

---

## 🟡 4. Мёртвый код и дубли

### 4.1. `ChatTree.vue` (6.3 KB) не импортируется нигде
```bash
# В App.vue:
import ChatList from './components/ChatList.vue';
# ChatTree нет
```
При этом `ChatTree` ссылается на `store.createFolderAction`, `store.deleteFolderAction`, `store.selectedFolderId.value` (в шаблоне `selectedFolderId === 'root'` — но это computed ref, `.value` нужен), `store.loadChatsForFolder()`. Полностью не рабочий компонент, но занимает 6.3 KB в бандле.

### 4.2. `App.vue` — `api` не используется
```js
const api = useApiClient({ configStore });
```
Переменная `api` ни разу не используется в setup/шаблоне. Мёртвый код.

### 4.3. `ChatList.vue` vs `ChatTree.vue` — два разных компонента для списка чатов
`ChatList` (2.5 KB) — простой список, используется в `App.vue`.
`ChatTree` (6.3 KB) — список + папки, не используется.
Дубль функциональности.

### 4.4. `payloadMsg` создаёт фиктивные id
```js
function payloadMsg(chatId, p) {
  return { id: p.id || chatId, ... };
}
```
Если бэкенд не прислал `p.id`, все сообщения от одного чата получат `id = chatId` → в `Messages.vue` `:key="m.id"` схлопнет их в один.

### 4.5. `useWebSocket` — `reconnectDelay` не растёт
```js
reconnectTimer = setTimeout(() => { connect(); }, reconnectDelay);
```
`maxReconnectDelay` объявлен, но `reconnectDelay` **никогда не увеличивается**. При недоступном бэкенде — вечный reconnect каждые 1000 мс. Не смертельно, но `maxReconnectDelay` — мёртвый код.

---

## 🟢 5. Что агент сделал правильно

- `store/config.js` — `vision` computed правильный (`llm.value.vision !== false`). Просто не используется.
- `stores/memory.js`, `stores/usage.js` — правильные actions под ТЗ.
- `api/memory.js`, `api/usage.js` — правильные пути (с `/api/`, поэтому URL-баг их не ломает).
- `debug.js` — аккуратный, с runtime toggle через `window.__SHamDebug`.
- `styles.css` — большой (18.4 KB), с темами.
- `main.js` — initTheme, bindThemeToggle работают (но `bindThemeToggle` вызывается после `mount`, что поздно для `#btn-theme` из `App.vue` — кнопка может ещё не быть в DOM. Хотя `mount` синхронный, обычно успевает).
- Тесты `__tests__/api.test.js` — 2 теста, проходят (значит `npm test` зелёный).

---

## 🎯 Приоритетный фикс-лист

### Обязательно (иначе фронт не работает)

1. **`api/client.js`** — приоритет операторов:
   ```js
   const url = this.baseUrl + (path.startsWith('/') ? path : '/' + path);
   ```
   Без этого `configStore.load()` не работает, `vision` никогда не придёт.

2. **`App.vue`** — зарегистрировать компоненты:
   ```js
   components: { ChatList, Messages, Composer, ToolPanel, MemoryPanel, UsageMeter },
   ```

3. **`App.vue`** — `chatStore.createChat()` → `chatStore.createChatInFolder()` (или добавить алиас в store).

4. **`App.vue`** — `chatStore.getActiveChat.title` → вынести в `computed`.

### Vision (главный вопрос)

5. **`Composer.vue`** — добавить vision-гейт + input:
   ```js
   import { useConfigStore } from '../stores/config.js';
   const configStore = useConfigStore();
   const canAttach = computed(() => configStore.vision);
   ```
   ```vue
   <label v-if="canAttach" class="icon-btn" title="Прикрепить изображение">
     <input type="file" accept="image/*" multiple @change="onFiles" hidden />
     📎
   </label>
   ```
   ```js
   async function onFiles(e) {
     for (const f of e.target.files) {
       const b64 = await new Promise((res, rej) => {
         const r = new FileReader();
         r.onload = () => res(r.result);
         r.onerror = rej;
         r.readAsDataURL(f);
       });
       images.value.push(b64);
     }
   }
   ```
   И в `sendMessage` в `App.vue` — страховка: если `!configStore.vision`, вырезать `images`:
   ```js
   const msg = { chatId: chatStore.activeChatId, ...payload };
   if (!configStore.vision) msg.images = [];
   ```

6. **Бэкенд `MessageAssembler.cpp`** — на всякий случай (старый `web/js/composer.js` ещё жив) тоже вырезать `image_url` при `vision=false`. В ТЗ этого не было, но без этого даже один старый фронт пробьёт защиту.

### Стриминг и WS

7. **`stores/chats.js`** — `upsertMessage` вместо `appendMessage` для `assistant_delta`.

8. **`stores/tools.js`** — добавить `appendToolCall(p)` и `appendToolResult(p)`.

9. **`Messages.vue`** — отображать tool_call/tool_result (даже минимально — как блок «вызван инструмент `X`»).

10. **`App.vue`** `chat_list` — вызвать `chatStore.load()`.

### Мелочи

11. **`MessageInput.vue`** — добавить `clear` в setup или убрать кнопку.

12. **`ChatTree.vue`** — либо импортировать в `App.vue` вместо `ChatList`, либо удалить (мёртвый код).

13. **`useWebSocket.js`** — `configStore.getWsUrl` → использовать `configStore.wsUrl` (computed):
    ```js
    if (wsConfig?.wsUrl?.value) { currentUrl = wsConfig.wsUrl.value; return currentUrl; }
    ```

14. **`useApiClient.js`** — убрать `getApiBaseUrl?.()` (не существует) или добавить в store.

---

## TL;DR

**Главное по твоему вопросу (незрячая модель):**
- **Кнопки/инпута для прикрепления картинок нет вообще** — attach сломан до того, как началась история про vision.
- **Vision-гейт отсутствует** — `configStore.vision` определяется правильно, но нигде не читается. Даже когда добавишь input, надо не забыть `v-if="configStore.vision"`.
- `MessageInput` имеет props `addImage/removeImage/images`, но `Composer` их не передаёт — задел есть, реализации нет.

**Плюс 4 бага, из-за которых фронт не запустится нормально:**
1. `ApiClient` — `baseUrl` игнорируется → config не грузится → `vision` не придёт.
2. `MemoryPanel`/`UsageMeter` не в `components` → не отрисуются.
3. `chatStore.createChat` не существует → «+ Новый чат» падает.
4. `chatStore.getActiveChat.title` → пустой заголовок в topbar.

Начни с `ApiClient` — без него даже проверить vision через UI не получится.



# ТЗ агенту — задача №1 из N

Оформлено в стиле `frontend/TASK_*.md`. Отдай агенту как есть.

---

```markdown
# Задача: Починить ApiClient (baseUrl игнорируется) — frontend

## Приоритет
**P0 — блокер.** Без этого не работает загрузка конфига, `configStore.vision`
не приходит с бэкенда, и все последующие задачи (vision-гейт, память, usage)
невозможно проверить через UI.

## Баг
В `frontend/src/api/client.js`, метод `request()`:

```js
const url = this.baseUrl + path.startsWith('/') ? path : '/' + path;
```

Из-за приоритета операторов (`+` выше `?:`) это вычисляется как:

```js
(this.baseUrl + path.startsWith('/')) ? path : '/' + path
```

- `path.startsWith('/')` возвращает `true` (boolean).
- `'api' + true` → `'apitrue'` (непустая строка → truthy).
- Условие всегда истинно → всегда возвращается `path` без `baseUrl`.
- `baseUrl` не приклеивается НИКОГДА.

## Симптомы (проверить после фикса — все должны исчезнуть)

1. `GET /config` вместо `GET /api/config` → **404**, `configStore.config` = `null`,
   `configStore.vision` = `true` (default из `llm.value.vision !== false`, т.к. `llm` пустой),
   `configStore.error` содержит ошибку.
2. `GET /working-directory` вместо `/api/working-directory` → **404**.
3. `GET /tools` в `ToolPanel.vue` вместо `/api/tools` → **404**, синхронизация инструментов не работает.
4. `GET /api/chats`, `GET /api/memory`, `GET /api/usage`, `POST /api/memory/search` —
   случайно работают, потому что путь в вызовах уже начинается с `/api`.

## Что сделать

В `frontend/src/api/client.js`, метод `request()`:

**Было:**
```js
const url = this.baseUrl + path.startsWith('/') ? path : '/' + path;
```

**Стало:**
```js
const url = this.baseUrl + (path.startsWith('/') ? path : '/' + path);
```

Или, эквивалентно:
```js
const url = path.startsWith('/')
  ? this.baseUrl + path
  : this.baseUrl + '/' + path;
```

Ничего больше не менять. Не рефакторить. Не трогать другие методы.

## Проверка (обязательно выполнить и показать результат)

1. Собрать фронт:
   ```bash
   cd frontend && npm run build
   ```
   Должно пройти без ошибок.

2. Запустить бэкенд (`SHam.exe` или `./SHam`) и открыть `http://localhost:8090/newindex.html`.

3. В DevTools → Network отфильтровать по `Fetch/XHR`. Проверить:
   - `GET /api/config` — статус **200**, в ответе есть `llm.vision === false`
     (у пользователя `config.json` c `"vision": false`).
   - `GET /api/working-directory` — статус **200** (не 404).
   - `GET /api/chats` — статус **200**.
   - `GET /api/tools` (после клика «Синхронизировать» в ToolPanel) — статус **200**.

4. В DevTools → Console проверить, что **нет** сообщений вида
   `API GET /config -> 404`.

5. В DevTools → Console выполнить:
   ```js
   window.__vueApp?.config?.globalProperties?.$pinia
     ?.state?.value?.config?.config?.llm?.vision
   ```
   Ожидание: **`false`**.
   (Если expression не работает — как минимум убедиться, что в Network
   `/api/config` вернул 200 и в Response есть `"vision": false`.)

## Что НЕ делать в этой задаче

- НЕ добавлять vision-гейт в `Composer.vue` — это следующая задача.
- НЕ чинить `chatStore.createChat` (падает «+ Новый чат»).
- НЕ регистрировать `MemoryPanel`/`UsageMeter` в `App.vue` components.
- НЕ трогать `MessageInput.vue`, `stores/*`, `composables/*`.
- НЕ рефакторить `ApiClient.request` целиком.

Одна задача = один фикс. Остальное — следующими ТЗ.

## Файлы
- Изменить: `frontend/src/api/client.js` (одна строка).

## Запомнить в память (memory tool)
> ApiClient baseUrl баг: `this.baseUrl + path.startsWith('/') ? path : '/' + path`
> из-за приоритета операторов игнорирует baseUrl. Исправлено в v0.3.x.
```

---

## Почему именно эта задача первая

Цепочка зависимостей:

```
ApiClient сломан
  → /config → 404
  → configStore.config = null
  → configStore.vision = true (ложный default)
  → нельзя проверить vision-гейт через UI
  → нельзя проверить /api/usage, /api/memory, /api/tools
```

Пока `ApiClient` не починен, **любая** следующая задача (vision-гейт, панель инструментов, usage meter) будет проверяться «на слепую» — потому что конфиг с бэкенда не приедет.

После этой задачи у тебя будет:
- работающий `configStore.vision === false` (при твоём `config.json`);
- работающий `GET /api/tools` в `ToolPanel` (sync начнёт возвращать список);
- подтверждённые 200-ки на `/api/config`, `/api/chats`, `/api/working-directory`.

И тогда следующая задача (vision-гейт в `Composer.vue`) уже будет проверяема предметно.

---

## Очередность (для себя, не для агента)

Когда №1 будет сделана и проверена, говори «готово» — пришлю №2.

1. **ApiClient baseUrl** ← сейчас
2. Vision-гейт в `Composer.vue` + `input[type=file]` + страховка в `App.sendMessage`
3. `App.vue` — регистрация `MemoryPanel`/`UsageMeter` в `components`, `chatStore.createChat` → `createChatInFolder`, `getActiveChat` → computed
4. `stores/tools.js` — `appendToolCall`/`appendToolResult` + отображение в `Messages.vue`
5. `stores/chats.js` — `upsertMessage` для `assistant_delta`, `chat_list` → `load()`, `chat_history` → `setActiveMessages`
6. `MessageInput.vue` — `clear` в setup (или убрать кнопку)
7. `useWebSocket.js` — `configStore.wsUrl` вместо `getWsUrl`
8. Бэкенд `MessageAssembler.cpp` — фильтр `image_url` при `vision=false` (страховка от старого `web/js/composer.js`)
9. `ChatTree.vue` — удалить или подключить (мёртвый код 6.3 KB)
10. Мелочи: `useApiClient` → `getApiBaseUrl`, `reconnectDelay` backoff и т.п.

Скажи, когда №1 будет готова (или пришли diff) — проверю, и сразу дам №2.