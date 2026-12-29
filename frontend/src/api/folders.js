/**
 * API-слой папок чата (folders).
 *
 * Тонкий слой поверх ApiClient. Функции с обработкой ошибок: все сетевые вызовы
 * оборачиваются в try/catch, а ошибки поднимается как `Error` с `.message`.
 *
 * Backend (src/Systems/HttpServer.cpp):
 *   GET    /api/folders[?parentId=]   -> { folders: [...] }
 *   POST   /api/folders               body={name}, query parentId -> объект папки (201)
 *   GET    /api/folders/:id            -> объект папки
 *   DELETE /api/folders/:id            -> { ok }
 *   PATCH  /api/folders/:id            body={name} -> { ok }
 *   POST   /api/folders/:id/moves      body={chatId, folderId} -> { ok }
 *
 * Объект папки: { id, name, parentId, created_at, updated_at }.
 * Корень — виртуальный id "root", не хранится на диске.
 */
import { debug } from '../debug.js';

/**
 * Форматирование сообщения об ошибке для пользователя.
 * @param {Error|string} e
 * @returns {string}
 */
function userMessage(e) {
  if (e instanceof Error) return e.message || 'Ошибка';
  return String(e);
}

/**
 * Получить список папок для указанного родителя.
 * parentId: '' | 'root' -> корень, иначе GET ?parentId=<id>.
 * @param {ApiClient} api
 * @param {string} [parentId]
 * @returns {Promise<string[]>}
 */
export function loadFolders(api, parentId = 'root') {
  const params = parentId && parentId !== 'root' ? { parentId } : undefined;
  return api.get('/api/folders', params)
    .then(res => (Array.isArray(res) ? res : (res?.folders ?? [])))
    .then(folders => { debug('folders.loadFolders', 'ok', folders.length); return folders; })
    .catch(e => { debug('folders.loadFolders', 'error', e); throw e; });
}

/**
 * Создать папку.
 * @param {ApiClient} api
 * @param {string} name
 * @param {string} [parentId]
 * @returns {Promise<Object>}
 */
export function createFolder(api, name, parentId = 'root') {
  return api.post('/api/folders', { name }, { parentId })
    .then(folder => { debug('folders.createFolder', 'ok', folder.id); return folder; })
    .catch(e => { debug('folders.createFolder', 'error', e); throw e; });
}

/**
 * Получить одну папку по id.
 * @param {ApiClient} api
 * @param {string} id
 * @returns {Promise<Object>}
 */
export function getFolder(api, id) {
  return api.get('/api/folders/' + encodeURIComponent(id))
    .then(folder => { debug('folders.getFolder', 'ok', folder.id); return folder; })
    .catch(e => { debug('folders.getFolder', 'error', e); throw e; });
}

/**
 * Переименовать папку.
 * @param {ApiClient} api
 * @param {string} id
 * @param {string} name
 * @returns {Promise<Object>}
 */
export function renameFolder(api, id, name) {
  return api.patch('/api/folders/' + encodeURIComponent(id), { name })
    .then(() => { debug('folders.renameFolder', 'ok', id); return true; })
    .catch(e => { debug('folders.renameFolder', 'error', e); throw e; });
}

/**
 * Удалить папку (рекурсивно вместе с потомками).
 * @param {ApiClient} api
 * @param {string} id
 * @returns {Promise<boolean>}
 */
export function deleteFolder(api, id) {
  return api.del('/api/folders/' + encodeURIComponent(id))
    .then(() => { debug('folders.deleteFolder', 'ok', id); return true; })
    .catch(e => { debug('folders.deleteFolder', 'error', e); throw e; });
}

/**
 * Перенести чат в папку.
 * @param {ApiClient} api
 * @param {string} chatId
 * @param {string} folderId  ('root' для корня)
 * @returns {Promise<boolean>}
 */
export function moveChat(api, chatId, folderId) {
  return api.post('/api/folders/' + encodeURIComponent(folderId) + '/moves', { chatId })
    .then(() => { debug('folders.moveChat', 'ok', chatId, folderId); return true; })
    .catch(e => { debug('folders.moveChat', 'error', e); throw e; });
}
