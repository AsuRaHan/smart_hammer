# План фронтендной реализации API каталогов чата

## Статус
- Backend уже реализован: `src/Systems/HttpServer.cpp` содержит эндпоинты `/api/folders`.
- `src/Systems/ChatStore.{h,cpp}` содержит методы Work with folders: `CreateFolder`, `GetFolder`, `ListFolders`, `UpdateFolder`, `DeleteFolder`, `MoveChat`.
- Фронтенд был откатан, поэтому нужно заново собрать фронтендный слой.

## Backend endpoints (уже есть)
- `GET /api/folders` — список папок (корень "root").
- `POST /api/folders?parentId=&body={name}` — создать папку.
- `GET /api/folders/:id` — одна папка.
- `DELETE /api/folders/:id` — удалить папку.
- `PATCH /api/folders/:id` — переименовать папку.
- `POST /api/folders/:id/moves` — перенести чат в папку.

## Фронтендные задачи

### 1. Состояние (web/js/store.js)
- Добавить в `state`:
  - `folders: []` — список папок.
  - `selectedFolderId: null` — текущая папка в sidebar.
- Упростить объект папки: `{id, name, parentId, created_at, updated_at}`.

### 2. API-слой (новый web/js/folderApi.js)
Функции с обработкой ошибок:
- `loadFolders(parentId?)` → GET `/api/folders` (query `parentId`).
- `createFolder(name, parentId)` → POST `/api/folders` с query `parentId` и body `{name}`.
- `getFolder(id)` → GET `/api/folders/:id`.
- `updateFolder(id, name)` → PATCH `/api/folders/:id` с body `{name}`.
- `deleteFolder(id)` → DELETE `/api/folders/:id`.
- `moveChat(chatId, folderId)` → POST `/api/folders/:id/moves` с body `{chatId, folderId}`.

### 3. UI-компонент (новый web/js/folders.js)
- Дерево папок в sidebar: раскрытие/свернутость, иерархия, иконки.
- Кнопка «+ Новая папка» с диалогом ввода имени.
- Кнопки реномена и удаления (context menu или tooltip).
- Отображение количества чатов в папке (через `/api/chats?folderId=` или клиентская фильтрация).
- Выделение папки при открытом чате.

### 4. Интеграция с chats.js
- `createChat()` — по умолчанию ставить чат в `selectedFolderId` (или root).
- При открытии чата — показывать папку чата в sidebar.
- Переключение папки — перезагружать чаты `GET /api/chats?folderId=...`.
- `moveChat` — обновлять папку чата в sidebar без полной перезагрузки.

### 5. index.html
- Добавить в sidebar блок `<nav class="folder-tree" id="folder-tree">`.
- Добавить модалку/диалог для создания папки.

### 6. Стиль (web/css/style.css)
- Стили для `.folder-tree`, `.folder-node`, `.folder__name`, `.folder__count`, `.folder__actions`.

### 7. Тестирование
- Сборка, проверка `/api/folders` в DevTools.
- CRUD через console.
- Подтверждение, что чаты работают без папок (root).

## Примечания
- Backend методы уже защищены мьютексом `ChatStore::m_mtx`; фронтенд не дублирует блокировки.
- Корень папок имеет id "root" и не хранится на диске.
- При создании чата поле `folderId` в `ChatData` уже существует; нужно передавать его при `Create`.
