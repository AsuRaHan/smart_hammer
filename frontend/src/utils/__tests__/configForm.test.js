import { describe, expect, it } from 'vitest';
import { getPath, setPath, diffConfig, countLeaves, applyMergePatch, deepClone } from '../configForm.js';
import { normalizeFolderId, childFoldersFromResponse, countByFolder, flattenTree } from '../folderTree.js';

describe('configForm', () => {
  const original = {
    app: { name: 'Smart Hammer', version: '0.3.1' },
    llm: { temperature: 0.7, top_p: 0.9, tags: ['a', 'b'], nested: { deep: { x: 1 } } },
    tools: { default_enabled: ['read_file', 'write_file'] },
  };

  it('getPath/setPath по dot-пути', () => {
    expect(getPath(original, 'llm.nested.deep.x')).toBe(1);
    expect(getPath(original, 'nope.nope')).toBeUndefined();
    const obj = {};
    setPath(obj, 'memory.embedder.model', 'x');
    expect(obj).toEqual({ memory: { embedder: { model: 'x' } } });
  });

  it('diffConfig возвращает только изменённые листья', () => {
    const draft = deepClone(original);
    draft.llm.temperature = 0.9;
    draft.llm.nested.deep.x = 2;
    draft.tools.default_enabled = ['read_file'];
    expect(diffConfig(original, draft)).toEqual({
      llm: { temperature: 0.9, nested: { deep: { x: 2 } } },
      tools: { default_enabled: ['read_file'] },
    });
    expect(countLeaves(diffConfig(original, draft))).toBe(3);
  });

  it('без изменений патч пустой', () => {
    expect(diffConfig(original, deepClone(original))).toEqual({});
    expect(countLeaves({})).toBe(0);
  });

  it('удалённый ключ → null, новый ключ добавляется', () => {
    const draft = deepClone(original);
    delete draft.llm.top_p;
    draft.llm.seed = 42;
    expect(diffConfig(original, draft)).toEqual({ llm: { seed: 42, top_p: null } });
  });

  it('applyMergePatch повторяет семантику бэкенда', () => {
    const target = { a: { b: 1, c: 2 }, list: [1, 2] };
    applyMergePatch(target, { a: { b: 10, c: null }, list: [9] });
    expect(target).toEqual({ a: { b: 10 }, list: [9] });
  });
});

describe('folderTree', () => {
  it('normalizeFolderId', () => {
    expect(normalizeFolderId('')).toBe('root');
    expect(normalizeFolderId(undefined)).toBe('root');
    expect(normalizeFolderId('root')).toBe('root');
    expect(normalizeFolderId('abc')).toBe('abc');
  });

  it('childFoldersFromResponse отбрасывает виртуальный корень', () => {
    const data = { folders: [
      { id: 'root', name: 'Корень', parentId: '' },
      { id: 'f1', name: 'Работа', parentId: 'root' },
    ] };
    expect(childFoldersFromResponse(data).map((f) => f.id)).toEqual(['f1']);
    expect(childFoldersFromResponse([])).toEqual([]);
  });

  it('countByFolder считает по папкам и всего', () => {
    const counts = countByFolder([
      { id: '1', folderId: 'root' },
      { id: '2' },
      { id: '3', folderId: 'f1' },
      { id: '4', folderId: 'f1' },
    ]);
    expect(counts).toEqual({ all: 4, root: 2, f1: 2 });
  });

  it('flattenTree идёт вглубь с учётом depth', () => {
    const byId = {
      root: { id: 'root', name: 'Корень', children: ['a', 'b'] },
      a: { id: 'a', name: 'A', children: ['a1'] },
      a1: { id: 'a1', name: 'A1', children: [] },
      b: { id: 'b', name: 'B', children: [] },
    };
    // root — глубина 0, его дети — 1, внуки — 2
    expect(flattenTree(byId).map((n) => `${n.name}@${n.depth}`)).toEqual(['A@1', 'A1@2', 'B@1']);
  });
});
