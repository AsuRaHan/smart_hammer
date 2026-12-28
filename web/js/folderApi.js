// folderApi.js — API-слой для папок чата. Обработка ошибок, query-параметры.
import { api } from './utils.js';

const BASE = '/api/folders';

function qs(params) {
    const parts = [];
    for (const [k, v] of Object.entries(params)) {
        if (v === undefined || v === null || v === '') continue;
        parts.push(`${encodeURIComponent(k)}=${encodeURIComponent(String(v))}`);
    }
    return parts.length ? '?' + parts.join('&') : '';
}

export async function loadFolders(parentId) {
    // parentId=null/undefined → корень ('root'), чтобы сервер не фильтровал по пустой строке.
    const pid = parentId ?? 'root';
    const url = `${BASE}${qs({ parentId: pid })}`;
    // console.log('[folders] loadFolders →', { url, parentId: pid });
    const data = await api('GET', url);
    // console.log('[folders] loadFolders ← raw response:', JSON.stringify(data));
    const list = data.folders ?? [];
    // console.log('[folders] loadFolders ← parsed count:', list.length, 'first:', list[0] && list[0].name);
    return list;
}

export async function createFolder(name, parentId) {
    const url = `${BASE}${qs({ parentId })}`;
    return api('POST', url, { name });
}

export async function getFolder(id) {
    const url = `${BASE}/${encodeURIComponent(id)}`;
    return api('GET', url);
}

export async function updateFolder(id, name) {
    const url = `${BASE}/${encodeURIComponent(id)}`;
    return api('PATCH', url, { name });
}

export async function deleteFolder(id) {
    const url = `${BASE}/${encodeURIComponent(id)}`;
    return api('DELETE', url);
}

export async function moveChat(chatId, folderId) {
    // Эндпоинт: POST /api/folders/:id/moves тело {chatId, folderId}
    const url = `${BASE}/${encodeURIComponent(folderId)}/moves`;
    return api('POST', url, { chatId, folderId });
}
