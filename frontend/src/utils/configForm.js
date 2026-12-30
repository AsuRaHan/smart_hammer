/**
 * Утилиты для редактора настроек: доступ по dot-пути, глубокая копия и
 * вычисление merge-patch (RFC 7386) — только изменённые листья.
 *
 * Бэкенд (POST /api/config) применяет merge-patch рекурсивно: вложенные объекты
 * накладываются, скаляры и массивы заменяются целиком, null удаляет ключ.
 */

/** Объект «как из JSON» (не массив, не null). */
export function isPlainObject(v) {
  return v !== null && typeof v === 'object' && !Array.isArray(v);
}

/** Значение по dot-пути: getPath(cfg, 'memory.embedder.model'). */
export function getPath(obj, path) {
  if (!path) return undefined;
  return path.split('.').reduce((acc, key) => (acc == null ? undefined : acc[key]), obj);
}

/** Устанавливает значение по dot-пути, создавая промежуточные объекты. */
export function setPath(obj, path, value) {
  const keys = path.split('.');
  let acc = obj;
  for (let i = 0; i < keys.length - 1; i++) {
    const k = keys[i];
    if (!isPlainObject(acc[k])) acc[k] = {};
    acc = acc[k];
  }
  acc[keys[keys.length - 1]] = value;
}

/** Глубокая копия через JSON (для конфига достаточно). */
export function deepClone(v) {
  if (v === undefined) return undefined;
  return JSON.parse(JSON.stringify(v));
}

/** Сравнение как в JSON: ключи объекта должны идти в одном порядке. */
export function jsonEqual(a, b) {
  const sa = JSON.stringify(a);
  const sb = JSON.stringify(b);
  return sa === sb;
}

/**
 * Merge-patch от original к draft: только изменившиеся листья.
 * Массивы считаются одним значением (заменяются целиком), удалённые ключи → null.
 * @returns {object} патч для POST /api/config
 */
export function diffConfig(original, draft) {
  const out = {};
  if (!isPlainObject(original) || !isPlainObject(draft)) return out;

  for (const key of Object.keys(draft)) {
    const a = original[key];
    const b = draft[key];
    if (jsonEqual(a, b)) continue;
    if (isPlainObject(a) && isPlainObject(b)) {
      const sub = diffConfig(a, b);
      if (Object.keys(sub).length) out[key] = sub;
    } else {
      out[key] = deepClone(b);
    }
  }
  for (const key of Object.keys(original)) {
    if (!(key in draft)) out[key] = null;
  }
  return out;
}

/** Число изменённых листьев в патче (для подписи «Сохранить (3)»). */
export function countLeaves(patch) {
  if (!isPlainObject(patch)) return 0;
  let n = 0;
  for (const v of Object.values(patch)) {
    if (isPlainObject(v)) n += countLeaves(v);
    else n += 1;
  }
  return n;
}

/** Применяет merge-patch к объекту (как бэкенд Config::MergePatch). */
export function applyMergePatch(target, patch) {
  if (!isPlainObject(patch)) return target;
  for (const [k, v] of Object.entries(patch)) {
    if (v === null) delete target[k];
    else if (isPlainObject(v)) {
      if (!isPlainObject(target[k])) target[k] = {};
      applyMergePatch(target[k], v);
    } else target[k] = deepClone(v);
  }
  return target;
}
