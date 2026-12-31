/**
 * Чистые помощники для дерева папок чатов (используются stores/folders.js).
 *
 * Бэкенд хранит папки в data/chats/folders/<id>.json, корень — виртуальный id "root".
 * GET /api/folders?parentId=X возвращает детей X (и всегда добавляет сам корень —
 * его отфильтровываем). Поле parentId в ответе бэкенд заполняет как "root" для всех,
 * поэтому родителя берём из запроса, а не из ответа.
 */

export const ROOT_ID = 'root';
export const ALL_ID = 'all';

/** "" | undefined | "root" → "root". */
export function normalizeFolderId(id) {
  return !id || id === ROOT_ID ? ROOT_ID : String(id);
}

/** Убирает виртуальный корень из ответа GET /api/folders. */
export function childFoldersFromResponse(data) {
  const list = Array.isArray(data?.folders) ? data.folders : (Array.isArray(data) ? data : []);
  return list.filter((f) => f && f.id && f.id !== ROOT_ID).map((f) => ({
    id: String(f.id),
    name: f.name || 'Папка',
    created_at: f.created_at || '',
    updated_at: f.updated_at || '',
  }));
}

/** Число чатов по папкам: { root: 3, '<uuid>': 1 } (+ всего в ключе 'all'). */
export function countByFolder(chats) {
  const counts = { all: 0, [ROOT_ID]: 0 };
  for (const c of chats || []) {
    counts.all += 1;
    const id = normalizeFolderId(c?.folderId);
    counts[id] = (counts[id] || 0) + 1;
  }
  return counts;
}

/**
 * Обход в глубину по загруженным узлам: [{ id, name, depth, childCount }].
 * Корень — глубина 0 (сам не включается), его дети — 1, внуки — 2.
 * @param {Record<string, {id:string,name:string,children:string[]}>} byId
 */
export function flattenTree(byId, rootId = ROOT_ID) {
  const out = [];
  const walk = (id, depth) => {
    const node = byId[id];
    if (!node) return;
    if (id !== rootId) out.push({ id: node.id, name: node.name, depth, childCount: node.children?.length || 0 });
    for (const childId of node.children || []) walk(childId, depth + 1);
  };
  walk(rootId, 0);
  return out;
}
