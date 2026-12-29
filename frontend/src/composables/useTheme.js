/**
 * Тема оформления: тёмная «графит + янтарь» по умолчанию, светлая — по кнопке.
 * Выбор сохраняется в localStorage (sham.theme).
 */
import { readonly, ref } from 'vue';

const KEY = 'sham.theme';
const theme = ref(readInitial());

function readInitial() {
  if (typeof document === 'undefined') return 'dark';
  const current = document.documentElement.dataset.theme;
  if (current === 'light' || current === 'dark') return current;
  return 'dark';
}

export function setTheme(next) {
  const value = next === 'light' ? 'light' : 'dark';
  theme.value = value;
  document.documentElement.dataset.theme = value;
  try { localStorage.setItem(KEY, value); } catch (_) { /* приватный режим */ }
  return value;
}

export function toggleTheme() {
  return setTheme(theme.value === 'dark' ? 'light' : 'dark');
}

export function useTheme() {
  return { theme: readonly(theme), setTheme, toggleTheme };
}
