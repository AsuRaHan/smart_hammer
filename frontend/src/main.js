/**
 * main.js — точка входа Vue приложения SHam.
 *
 * Включает отладочный логгер. Отключить: window.__SHamDebug = false
 */
import { createApp } from 'vue';
import { createPinia } from 'pinia';
import App from './App.vue';
import './styles.css';
import { debug, setDebugEnabled, enableDebug, disableDebug } from './debug.js';

debug('main', 'entry, debug enabled=', typeof window !== 'undefined' ? window.__SHamDebug : 'n/a');

const app = createApp(App);
app.use(createPinia());

// Переключение черной/белой темы: кликаем по кнопке #btn-theme.
function bindThemeToggle() {
  const btn = document.getElementById('btn-theme');
  if (!btn) {
    debug('main', 'btn-theme not found');
    return;
  }
  btn.addEventListener('click', () => {
    const theme = document.documentElement.dataset.theme;
    const next = theme === 'light' ? 'dark' : 'light';
    document.documentElement.dataset.theme = next;
    try { localStorage.setItem('sham.theme', next); } catch (_) {}
  });
}

// Инициализируем при монте, чтобы не зависеть от порядка загрузки скрипта.
app.mount('#app');

// Устанавливаем тему до первого рендера (если уже сохранена).
(function initTheme() {
  try {
    const t = localStorage.getItem('sham.theme');
    if (t !== 'light' && t !== 'dark') {
      t = window.matchMedia('(prefers-color-scheme: light)').matches
        ? 'light' : 'dark';
    }
    document.documentElement.dataset.theme = t;
  } catch (_) {}
})();

bindThemeToggle();
