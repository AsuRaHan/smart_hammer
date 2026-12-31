/**
 * main.js — точка входа Vue-приложения SHam.
 *
 * Отладочный лог включается через window.__SHamDebug = true, localStorage
 * 'sham.debug=1' или ?debug=1 (см. debug.js).
 */
import { createApp } from 'vue';
import { createPinia } from 'pinia';
import App from './App.vue';
import './styles.css';

createApp(App).use(createPinia()).mount('#app');
